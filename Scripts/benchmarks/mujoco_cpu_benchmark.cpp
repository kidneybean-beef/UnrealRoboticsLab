// Standalone mj_step throughput benchmark for URLab's bundled MuJoCo.

#include <mujoco/mujoco.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace {

constexpr char kTrajectoryMagic[] = "MJCPUB01";

struct MjDataDeleter {
  void operator()(mjData* Data) const { mj_deleteData(Data); }
};

struct MjModelDeleter {
  void operator()(mjModel* Model) const { mj_deleteModel(Model); }
};

using DataPtr = std::unique_ptr<mjData, MjDataDeleter>;
using ModelPtr = std::unique_ptr<mjModel, MjModelDeleter>;

struct Trajectory {
  uint32_t Nq = 0;
  uint32_t Nv = 0;
  uint32_t Nu = 0;
  uint32_t NStep = 0;
  std::vector<double> Qpos;
  std::vector<double> Qvel;
  std::vector<double> Controls;
};

struct WorkerStats {
  uint64_t Contacts = 0;
  uint64_t Constraints = 0;
  double SolverIterations = 0.0;
  bool Finite = true;
  bool AffinityApplied = true;
};

template <typename T>
void ReadExact(std::ifstream& Stream, T* Destination, size_t Count, const char* Field) {
  const size_t Bytes = sizeof(T) * Count;
  Stream.read(reinterpret_cast<char*>(Destination), static_cast<std::streamsize>(Bytes));
  if (!Stream || static_cast<size_t>(Stream.gcount()) != Bytes) {
    throw std::runtime_error(std::string("truncated trajectory field: ") + Field);
  }
}

Trajectory LoadTrajectory(const std::string& Path) {
  std::ifstream Stream(Path, std::ios::binary);
  if (!Stream) {
    throw std::runtime_error("could not open trajectory: " + Path);
  }

  char Magic[8];
  ReadExact(Stream, Magic, 8, "magic");
  if (std::memcmp(Magic, kTrajectoryMagic, 8) != 0) {
    throw std::runtime_error("invalid trajectory magic");
  }

  Trajectory Result;
  ReadExact(Stream, &Result.Nq, 1, "nq");
  ReadExact(Stream, &Result.Nv, 1, "nv");
  ReadExact(Stream, &Result.Nu, 1, "nu");
  ReadExact(Stream, &Result.NStep, 1, "nstep");
  if (Result.NStep == 0) {
    throw std::runtime_error("trajectory contains no controls");
  }

  Result.Qpos.resize(Result.Nq);
  Result.Qvel.resize(Result.Nv);
  Result.Controls.resize(static_cast<size_t>(Result.NStep) * Result.Nu);
  ReadExact(Stream, Result.Qpos.data(), Result.Qpos.size(), "qpos");
  ReadExact(Stream, Result.Qvel.data(), Result.Qvel.size(), "qvel");
  ReadExact(Stream, Result.Controls.data(), Result.Controls.size(), "ctrl");
  return Result;
}

ModelPtr LoadModel(const std::string& Path) {
  char Error[1024] = {};
  mjModel* Raw = nullptr;
  if (Path.size() >= 4 && Path.substr(Path.size() - 4) == ".mjb") {
    Raw = mj_loadModel(Path.c_str(), nullptr);
  } else {
    Raw = mj_loadXML(Path.c_str(), nullptr, Error, sizeof(Error));
  }
  if (!Raw) {
    throw std::runtime_error(
        Error[0] ? std::string(Error) : "could not load model: " + Path);
  }
  return ModelPtr(Raw);
}

void InitializeData(
    const mjModel* Model,
    mjData* Data,
    const Trajectory& Replay,
    int WarmupSteps) {
  mj_resetData(Model, Data);
  mju_copy(Data->qpos, Replay.Qpos.data(), Model->nq);
  mju_copy(Data->qvel, Replay.Qvel.data(), Model->nv);
  mju_zero(Data->ctrl, Model->nu);
  mj_forward(Model, Data);

  for (int Step = 0; Step < WarmupSteps; ++Step) {
    mj_step(Model, Data);
  }
}

double SolverIterations(const mjData* Data) {
  const int Islands = std::max(1, std::min(Data->nisland, mjNISLAND));
  if (Islands == 1) {
    return Data->solver_niter[0];
  }
  double Sum = 0.0;
  for (int Island = 0; Island < Islands; ++Island) {
    Sum += Data->solver_niter[Island];
  }
  return Sum / Islands;
}

void RunWorker(
    int WorkerId,
    int Cpu,
    const mjModel* Model,
    mjData* Data,
    const Trajectory& Replay,
    double NoiseStd,
    double NoiseRate,
    WorkerStats& Stats) {
#if defined(__linux__)
  if (Cpu >= 0) {
    cpu_set_t CpuSet;
    CPU_ZERO(&CpuSet);
    if (Cpu >= CPU_SETSIZE) {
      Stats.AffinityApplied = false;
      Stats.Finite = false;
      return;
    }
    CPU_SET(Cpu, &CpuSet);
    Stats.AffinityApplied =
        pthread_setaffinity_np(pthread_self(), sizeof(CpuSet), &CpuSet) == 0;
    if (!Stats.AffinityApplied) {
      Stats.Finite = false;
      return;
    }
  }
#else
  if (Cpu >= 0) {
    Stats.AffinityApplied = false;
    Stats.Finite = false;
    return;
  }
#endif

  const double Rate = std::exp(-Model->opt.timestep / NoiseRate);
  const double Scale = NoiseStd * std::sqrt(1.0 - Rate * Rate);

  for (uint32_t Step = 0; Step < Replay.NStep; ++Step) {
    const double* Center = Replay.Controls.data() + static_cast<size_t>(Step) * Model->nu;
    for (int Actuator = 0; Actuator < Model->nu; ++Actuator) {
      double Midpoint = Center[Actuator];
      double HalfRange = 1.0;
      if (Model->actuator_ctrllimited[Actuator]) {
        const mjtNum* Range = Model->actuator_ctrlrange + 2 * Actuator;
        HalfRange = 0.5 * (Range[1] - Range[0]);
      }
      double Control =
          Rate * Data->ctrl[Actuator] + (1.0 - Rate) * Midpoint;
      Control +=
          Scale * HalfRange *
          (2.0 * mju_Halton(
                     static_cast<int>((Step + 1) * (WorkerId + 1)),
                     Actuator + 2) -
           1.0);
      if (Model->actuator_ctrllimited[Actuator]) {
        const mjtNum* Range = Model->actuator_ctrlrange + 2 * Actuator;
        Control = mju_clip(Control, Range[0], Range[1]);
      }
      Data->ctrl[Actuator] = Control;
    }

    mj_step(Model, Data);
    Stats.Contacts += Data->ncon;
    Stats.Constraints += Data->nefc;
    Stats.SolverIterations += SolverIterations(Data);
  }

  for (int Index = 0; Index < Model->nq; ++Index) {
    Stats.Finite = Stats.Finite && std::isfinite(Data->qpos[Index]);
  }
}

int ParsePositiveInt(const char* Text, const char* Name) {
  char* End = nullptr;
  const long Value = std::strtol(Text, &End, 10);
  if (!End || *End != '\0' || Value <= 0 || Value > 4096) {
    throw std::runtime_error(std::string(Name) + " must be in [1, 4096]");
  }
  return static_cast<int>(Value);
}

int ParseNonNegativeInt(const char* Text, const char* Name) {
  char* End = nullptr;
  const long Value = std::strtol(Text, &End, 10);
  if (!End || *End != '\0' || Value < 0 || Value > 100000000) {
    throw std::runtime_error(std::string(Name) + " must be in [0, 100000000]");
  }
  return static_cast<int>(Value);
}

std::vector<int> ParseCpuList(const char* Text, int Workers) {
  std::vector<int> Result;
  if (!Text) {
    return std::vector<int>(Workers, -1);
  }

  const std::string Input(Text);
  size_t Start = 0;
  while (Start <= Input.size()) {
    const size_t End = Input.find(',', Start);
    const std::string Token = Input.substr(Start, End - Start);
    if (Token.empty()) {
      throw std::runtime_error("CPU list contains an empty entry");
    }
    const int Cpu = ParseNonNegativeInt(Token.c_str(), "CPU ID");
    if (std::find(Result.begin(), Result.end(), Cpu) != Result.end()) {
      throw std::runtime_error("CPU list contains duplicate CPU IDs");
    }
    Result.push_back(Cpu);
    if (End == std::string::npos) {
      break;
    }
    Start = End + 1;
  }
  if (static_cast<int>(Result.size()) != Workers) {
    throw std::runtime_error(
        "CPU list length must match worker count: cpus=" +
        std::to_string(Result.size()) + " workers=" + std::to_string(Workers));
  }
  return Result;
}

double ParseDouble(const char* Text, const char* Name, bool AllowZero) {
  char* End = nullptr;
  const double Value = std::strtod(Text, &End);
  if (!End || *End != '\0' || !std::isfinite(Value) ||
      (AllowZero ? Value < 0.0 : Value <= 0.0)) {
    throw std::runtime_error(std::string("invalid ") + Name);
  }
  return Value;
}

}  // namespace

int main(int Argc, char** Argv) {
  if (Argc != 7 && Argc != 8) {
    std::fprintf(
        stderr,
        "Usage: %s MODEL TRAJECTORY WORKERS NOISE_STD NOISE_RATE WARMUP_STEPS "
        "[CPU_LIST]\n",
        Argv[0]);
    return 2;
  }

  try {
    const int Workers = ParsePositiveInt(Argv[3], "workers");
    const double NoiseStd = ParseDouble(Argv[4], "noise_std", true);
    const double NoiseRate = ParseDouble(Argv[5], "noise_rate", false);
    const int WarmupSteps = ParseNonNegativeInt(Argv[6], "warmup_steps");
    const std::vector<int> WorkerCpus =
        ParseCpuList(Argc == 8 ? Argv[7] : nullptr, Workers);
    const Trajectory Replay = LoadTrajectory(Argv[2]);
    ModelPtr Model = LoadModel(Argv[1]);

    if (Replay.Nq != static_cast<uint32_t>(Model->nq) ||
        Replay.Nv != static_cast<uint32_t>(Model->nv) ||
        Replay.Nu != static_cast<uint32_t>(Model->nu)) {
      throw std::runtime_error(
          "trajectory dimensions do not match model: replay=(" +
          std::to_string(Replay.Nq) + "," + std::to_string(Replay.Nv) + "," +
          std::to_string(Replay.Nu) + ") model=(" +
          std::to_string(Model->nq) + "," + std::to_string(Model->nv) + "," +
          std::to_string(Model->nu) + ")");
    }

    std::vector<DataPtr> Data;
    std::vector<WorkerStats> Stats(Workers);
    Data.reserve(Workers);
    for (int Worker = 0; Worker < Workers; ++Worker) {
      Data.emplace_back(mj_makeData(Model.get()));
      if (!Data.back()) {
        throw std::runtime_error("could not allocate mjData");
      }
      InitializeData(Model.get(), Data.back().get(), Replay, WarmupSteps);
    }

    std::vector<std::thread> Threads;
    Threads.reserve(Workers);
    const auto Start = std::chrono::steady_clock::now();
    for (int Worker = 0; Worker < Workers; ++Worker) {
      Threads.emplace_back(
          RunWorker,
          Worker,
          WorkerCpus[Worker],
          Model.get(),
          Data[Worker].get(),
          std::cref(Replay),
          NoiseStd,
          NoiseRate,
          std::ref(Stats[Worker]));
    }
    for (std::thread& Thread : Threads) {
      Thread.join();
    }
    const auto End = std::chrono::steady_clock::now();
    const double Runtime = std::chrono::duration<double>(End - Start).count();

    uint64_t Contacts = 0;
    uint64_t Constraints = 0;
    double Iterations = 0.0;
    int Converged = 0;
    for (const WorkerStats& Worker : Stats) {
      Contacts += Worker.Contacts;
      Constraints += Worker.Constraints;
      Iterations += Worker.SolverIterations;
      Converged += Worker.Finite ? 1 : 0;
    }

    const uint64_t TotalSteps =
        static_cast<uint64_t>(Workers) * Replay.NStep;
    std::printf("mujoco_version: %s\n", mj_versionString());
    std::printf("workers: %d\n", Workers);
    if (Argc == 8) {
      std::printf("worker_cpus:");
      for (int Cpu : WorkerCpus) {
        std::printf(" %d", Cpu);
      }
      std::printf("\n");
    } else {
      std::printf("worker_cpus: scheduler\n");
    }
    std::printf("steps_per_worker: %u\n", Replay.NStep);
    std::printf("warmup_steps: %d\n", WarmupSteps);
    std::printf("total_steps: %llu\n", static_cast<unsigned long long>(TotalSteps));
    std::printf("run_time_s: %.6f\n", Runtime);
    std::printf(
        "trajectory_steps_per_second: %.3f\n",
        Replay.NStep / Runtime);
    std::printf(
        "aggregate_steps_per_second: %.3f\n",
        TotalSteps / Runtime);
    std::printf(
        "time_per_global_step_us: %.3f\n",
        1.0e6 * Runtime / Replay.NStep);
    std::printf("steps_per_second: %.3f\n", TotalSteps / Runtime);
    std::printf(
        "realtime_factor: %.3f\n",
        TotalSteps * Model->opt.timestep / Runtime);
    std::printf("time_per_step_us: %.3f\n", 1.0e6 * Runtime / TotalSteps);
    std::printf("solver_iterations_per_step: %.3f\n", Iterations / TotalSteps);
    std::printf(
        "contacts_per_step: %.3f\n",
        static_cast<double>(Contacts) / TotalSteps);
    std::printf(
        "constraints_per_step: %.3f\n",
        static_cast<double>(Constraints) / TotalSteps);
    std::printf("converged_worlds: %d/%d\n", Converged, Workers);
    return Converged == Workers ? 0 : 3;
  } catch (const std::exception& Error) {
    std::fprintf(stderr, "error: %s\n", Error.what());
    return 1;
  }
}
