#include "src/Simulation.h"
#include "src/MPIUtilities.h"
#include "src/yaml-editor.h"
#include "src/modules/Prescribed.h"
#include <yaml-cpp/yaml.h>

#ifdef KYNEMA_DRIVER_ENABLE_SGF
#include "src/modules/KynemaSGF.h"
#endif
#ifdef KYNEMA_DRIVER_ENABLE_UGF
#include "src/modules/KynemaUGF.h"
#endif
#ifdef KYNEMA_DRIVER_ENABLE_FMB
#include "src/modules/KynemaFMB.h"
#include <Kokkos_Core.hpp>
#endif
#ifdef KYNEMA_DRIVER_ENABLE_ROCM
#include <hip/hip_runtime.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string usage(const char* name)
{
    return std::string("usage: ") + name +
           " [--sgf NPROCS] [--ugf NPROCS] [--fmb NPROCS] input_file\n"
           "  Each selected module type defaults to all MPI ranks.\n"
           "  Instances of a module type partition its ranks; module types may "
           "overlap.\n"
           "  YAML keys: kynema_sgf_inp, kynema_ugf_inp, kynema_fmb_inp.\n"
           "  UGF and FMB accept a filename or list; ugf_procs and fmb_procs\n"
           "  optionally specify the rank count per instance.\n"
           "  prescribed_inp accepts a file or list of force schedules, each\n"
           "  co-located with its target: target_fmb (one-based instance) or\n"
           "  target_sgf (label of a CoupledLine actuator).\n"
           "  additional_picard_iterations maps module types to lists of\n"
           "  nonnegative per-instance correction counts (default zero).\n"
           "  Modules are enabled at build time with "
           "KYNEMA_DRIVER_ENABLE_SGF,\n"
           "  KYNEMA_DRIVER_ENABLE_UGF and KYNEMA_DRIVER_ENABLE_FMB.\n";
}

struct Options
{
    int sgf, ugf, fmb;
    bool sgf_set{false}, ugf_set{false}, fmb_set{false};
    bool help{false};
    std::string input;
};

Options parse_options(int argc, char** argv, int size)
{
    Options result{size, size, size, false, false, false, false, {}};
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            result.help = true;
        } else if (arg == "--sgf" || arg == "--ugf" || arg == "--fmb") {
            if (++i == argc)
                throw std::runtime_error(arg + " requires a rank count");
            const std::string value = argv[i];
            int count = 0;
            const auto parsed = std::from_chars(
                value.data(), value.data() + value.size(), count);
            if (parsed.ec != std::errc{} ||
                parsed.ptr != value.data() + value.size() || count < 1 ||
                count > size)
                throw std::runtime_error(
                    arg + " rank count must be between 1 and MPI size");
            int* target = arg == "--sgf"   ? &result.sgf
                          : arg == "--ugf" ? &result.ugf
                                           : &result.fmb;
            bool* specified = arg == "--sgf"   ? &result.sgf_set
                              : arg == "--ugf" ? &result.ugf_set
                                               : &result.fmb_set;
            if (*specified)
                throw std::runtime_error(arg + " specified more than once");
            *target = count;
            *specified = true;
        } else if (!arg.empty() && arg[0] == '-') {
            throw std::runtime_error("Unknown option: " + arg);
        } else if (result.input.empty()) {
            result.input = arg;
        } else {
            throw std::runtime_error(
                "Only one driver input file may be supplied");
        }
    }
    if (!result.help && result.input.empty())
        throw std::runtime_error(usage(argv[0]));
    return result;
}

YAML::Node input_list(const YAML::Node& node, const char* key)
{
    YAML::Node result(YAML::NodeType::Sequence);
    const YAML::Node input = node[key];
    if (!input) return result;
    if (input.IsScalar())
        result.push_back(input);
    else if (input.IsSequence())
        result = input;
    else
        throw std::runtime_error(
            std::string(key) + " must be a filename or sequence");
    if (result.size() == 0)
        throw std::runtime_error(std::string(key) + " cannot be empty");
    return result;
}

std::vector<int>
partition(const YAML::Node& node, const char* key, int count, int ranks)
{
    if (count == 0) return {};
    if (ranks < count)
        throw std::runtime_error(
            std::string(key) + ": not enough ranks for instances");
    std::vector<int> sizes;
    if (node[key]) {
        sizes = node[key].as<std::vector<int>>();
        if (static_cast<int>(sizes.size()) != count ||
            std::any_of(
                sizes.begin(), sizes.end(), [](int n) { return n < 1; }) ||
            std::accumulate(sizes.begin(), sizes.end(), 0) != ranks)
            throw std::runtime_error(
                std::string(key) +
                " must give one positive rank count per instance summing to "
                "the CLI count");
    } else {
        sizes.assign(count, ranks / count);
        for (int i = count - ranks % count; i < count; ++i) ++sizes[i];
    }
    return sizes;
}

std::vector<int>
picard_counts(const YAML::Node& config, const char* key, std::size_t count)
{
    if (!config || !config[key]) return std::vector<int>(count, 0);
    const auto value = config[key];
    if (!count || !value.IsSequence() || value.size() != count)
        throw std::runtime_error(
            std::string("additional_picard_iterations.") + key +
            " must contain one count per selected instance");
    const auto counts = value.as<std::vector<int>>();
    if (std::any_of(counts.begin(), counts.end(), [](int n) { return n < 0; }))
        throw std::runtime_error(
            std::string("additional_picard_iterations.") + key +
            " counts must be nonnegative");
    return counts;
}

std::vector<MPI_Comm> communicators(const std::vector<int>& sizes, int size)
{
    std::vector<MPI_Comm> result;
    int start = size - std::accumulate(sizes.begin(), sizes.end(), 0);
    for (int n : sizes) {
        result.push_back(driver::create_subcomm(MPI_COMM_WORLD, n, start));
        start += n;
    }
    return result;
}

bool participating(const std::vector<MPI_Comm>& comms)
{
    return std::any_of(comms.begin(), comms.end(), [](MPI_Comm c) {
        return c != MPI_COMM_NULL;
    });
}

void free_comms(std::vector<MPI_Comm>& comms)
{
    for (auto& comm : comms)
        if (comm != MPI_COMM_NULL) MPI_Comm_free(&comm);
}

int run(int argc, char** argv, int size, int rank)
{
    const auto options = parse_options(argc, argv, size);
    if (options.help) {
        if (rank == 0) std::cout << usage(argv[0]);
        return 0;
    }
    const YAML::Node doc = YAML::LoadFile(options.input);
    const YAML::Node node = doc["kynema_driver"];
    if (!node || !node.IsMap())
        throw std::runtime_error("Missing kynema_driver mapping");
    const bool sgf = static_cast<bool>(node["kynema_sgf_inp"]);
    const YAML::Node ugf = input_list(node, "kynema_ugf_inp");
    const YAML::Node fmb = input_list(node, "kynema_fmb_inp");
    const YAML::Node prescribed = input_list(node, "prescribed_inp");
    std::vector<YAML::Node> prescribed_inputs(fmb.size());
    std::vector<YAML::Node> sgf_prescribed_inputs;
    std::set<std::string> sgf_prescribed_labels;
    for (const auto& file : prescribed) {
        const auto input = YAML::LoadFile(file.as<std::string>());
        if (static_cast<bool>(input["target_fmb"]) ==
            static_cast<bool>(input["target_sgf"]))
            throw std::runtime_error(
                "A prescribed input needs either target_fmb or target_sgf");
        if (input["target_sgf"]) {
            if (!sgf)
                throw std::runtime_error(
                    "Prescribed target_sgf requires kynema_sgf_inp");
            if (!sgf_prescribed_labels
                     .insert(input["target_sgf"].as<std::string>())
                     .second)
                throw std::runtime_error(
                    "Only one prescribed module is allowed per SGF actuator");
            sgf_prescribed_inputs.push_back(input);
            continue;
        }
        const int target = input["target_fmb"].as<int>();
        if (target < 1 || static_cast<size_t>(target) > fmb.size())
            throw std::runtime_error("Prescribed target_fmb is out of range");
        if (!prescribed_inputs[target - 1].IsNull())
            throw std::runtime_error(
                "Only one prescribed module is allowed per FMB instance");
        prescribed_inputs[target - 1] = input;
    }
    if (!sgf && ugf.size() == 0 && fmb.size() == 0)
        throw std::runtime_error("No modules specified in kynema_driver");
    if (static_cast<size_t>(sgf) + ugf.size() > 1) {
        if (ugf.size() && !node["ugf_vars"])
            throw std::runtime_error("Overset UGF requires ugf_vars");
        if (sgf && (!node["sgf_cell_vars"] || !node["sgf_node_vars"]))
            throw std::runtime_error(
                "Overset SGF requires sgf_cell_vars and sgf_node_vars");
    }
    if ((options.sgf_set && !sgf) || (options.ugf_set && ugf.size() == 0) ||
        (options.fmb_set && fmb.size() == 0))
        throw std::runtime_error(
            "Rank option provided for a module not selected in YAML");
#ifndef KYNEMA_DRIVER_ENABLE_SGF
    if (sgf)
        throw std::runtime_error("Kynema-SGF is not enabled in this build");
#endif
#ifndef KYNEMA_DRIVER_ENABLE_UGF
    if (ugf.size())
        throw std::runtime_error("Kynema-UGF is not enabled in this build");
#endif
#ifndef KYNEMA_DRIVER_ENABLE_FMB
    if (fmb.size())
        throw std::runtime_error("Kynema-FMB is not enabled in this build");
#endif
    const int steps =
        node["num_timesteps"] ? node["num_timesteps"].as<int>() : -1;
    const double max_time =
        node["max_time"] ? node["max_time"].as<double>() : -1.;
    const auto picard = node["additional_picard_iterations"];
    if (picard && !picard.IsMap())
        throw std::runtime_error(
            "additional_picard_iterations must be a mapping of module types, "
            "not a scalar");
    if (picard) {
        for (const auto& entry : picard) {
            const auto key = entry.first.as<std::string>();
            if (key != "sgf" && key != "ugf" && key != "fmb" &&
                key != "prescribed")
                throw std::runtime_error(
                    "Unknown additional_picard_iterations module: " + key);
        }
    }
    const auto sgf_picard = picard_counts(picard, "sgf", sgf ? 1 : 0);
    const auto ugf_picard = picard_counts(picard, "ugf", ugf.size());
    const auto fmb_picard = picard_counts(picard, "fmb", fmb.size());
    const auto prescribed_picard =
        picard_counts(picard, "prescribed", fmb.size());
    for (std::size_t i = 0; i < fmb.size(); ++i)
        if (prescribed_inputs[i].IsNull() && prescribed_picard[i] != 0)
            throw std::runtime_error(
                "additional_picard_iterations.prescribed refers to a missing "
                "prescribed module");
    const int nonlinear = node["nonlinear_iterations"]
                              ? node["nonlinear_iterations"].as<int>()
                              : 1;
    if ((steps <= 0 && max_time <= 0.) || nonlinear < 1)
        throw std::runtime_error(
            "Specify positive num_timesteps or max_time, positive "
            "nonlinear_iterations");

    auto ugf_comms = communicators(
        partition(node, "ugf_procs", ugf.size(), options.ugf), size);
    auto fmb_comms = communicators(
        partition(node, "fmb_procs", fmb.size(), options.fmb), size);
    MPI_Comm sgf_comm =
        sgf ? driver::create_subcomm(MPI_COMM_WORLD, options.sgf, 0)
            : MPI_COMM_NULL;
    const bool has_ugf = participating(ugf_comms);
    const bool has_fmb = participating(fmb_comms);
    (void)has_ugf;
    (void)has_fmb;

    {
        driver::Simulation sim(MPI_COMM_WORLD);
        sim.set_holemap_alg(
            node["use_adaptive_holemap"]
                ? node["use_adaptive_holemap"].as<bool>()
                : false);
        if (node["composite_body"]) {
            const auto body = node["composite_body"];
            sim.set_composite_num(body.size());
            for (size_t i = 0; i < body.size(); ++i) {
                const auto item = body[i];
                sim.set_composite_body(
                    i, item["num_body_tags"].as<int>(),
                    item["body_tags"].as<std::vector<int>>(),
                    item["dominance_tags"].as<std::vector<int>>(),
                    item["search_tolerance"].as<double>());
            }
        }
#ifdef KYNEMA_DRIVER_ENABLE_SGF
        if (sgf_comm != MPI_COMM_NULL) {
            kynema_sgf::ModuleInterface::initialize_runtime(
                sgf_comm, node["kynema_sgf_inp"].as<std::string>());
        }
#endif
#ifdef KYNEMA_DRIVER_ENABLE_UGF
        // UGF initializes Kokkos before FMB can reuse it on overlapping ranks.
        if (has_ugf) driver::KynemaUGFInterface::initialize();
#endif
#ifdef KYNEMA_DRIVER_ENABLE_FMB
        if (has_fmb && !Kokkos::is_initialized()) Kokkos::initialize();
#endif
#ifdef KYNEMA_DRIVER_ENABLE_UGF
        for (size_t i = 0; i < ugf.size(); ++i) {
            if (ugf_comms[i] == MPI_COMM_NULL) continue;
            const auto instance = ugf[i];
            const bool mapped = instance.IsMap();
            const auto file =
                mapped ? instance["base_input_file"].as<std::string>()
                       : instance.as<std::string>();
            const auto logfile =
                mapped && instance["logfile"]
                    ? instance["logfile"].as<std::string>()
                    : driver::KynemaUGFInterface::change_file_name_suffix(
                          file, ".log", mapped ? static_cast<int>(i) : -1);
            YAML::Node config = YAML::LoadFile(file);
            if (node["ugf_replace_all"])
                YEDIT::find_and_replace(config, node["ugf_replace_all"]);
            if (mapped && instance["replace"])
                YEDIT::find_and_replace(config, instance["replace"]);
            int comm_rank = 0;
            MPI_Comm_rank(ugf_comms[i], &comm_rank);
            if (mapped && instance["write_final_yaml_to_disk"] &&
                instance["write_final_yaml_to_disk"].as<bool>() &&
                comm_rank == 0) {
                std::ofstream output(
                    driver::KynemaUGFInterface::change_file_name_suffix(
                        logfile, ".yaml"));
                if (!output) throw std::runtime_error("Cannot write UGF YAML");
                output << config;
            }
            auto& module = sim.register_module<driver::KynemaUGF>(
                ugf_comms[i], static_cast<int>(i + 1), ugf_comms[i], config,
                logfile,
                node["ugf_vars"]
                    ? node["ugf_vars"].as<std::vector<std::string>>()
                    : std::vector<std::string>{});
            sim.set_additional_picard_iterations(module, ugf_picard[i]);
        }
#endif
#ifdef KYNEMA_DRIVER_ENABLE_SGF
        if (sgf_comm != MPI_COMM_NULL) {
            const auto cvars =
                node["sgf_cell_vars"]
                    ? node["sgf_cell_vars"].as<std::vector<std::string>>()
                    : std::vector<std::string>{};
            const auto nvars =
                node["sgf_node_vars"]
                    ? node["sgf_node_vars"].as<std::vector<std::string>>()
                    : std::vector<std::string>{};
            auto& module =
                sim.register_module<driver::KynemaSGF>(sgf_comm, cvars, nvars);
            sim.set_additional_picard_iterations(module, sgf_picard[0]);
            for (const auto& input : sgf_prescribed_inputs) {
                using Phase = driver::Simulation::ExchangePhase;
                int comm_rank = 0;
                MPI_Comm_rank(sgf_comm, &comm_rank);
                auto& source = sim.register_module_no_tioga<driver::Prescribed>(
                    sgf_comm, input, comm_rank == 0);
                sim.connect_modules(module, source, Phase::initialization);
                // What the actuator samples at the end of a step, for output
                if (input["output"])
                    sim.connect_modules(module, source, Phase::end_of_step);
                sim.connect_modules(source, module, Phase::initialization);
                sim.connect_modules(source, module, Phase::end_of_step);
            }
        }
#endif
#ifdef KYNEMA_DRIVER_ENABLE_FMB
        for (size_t i = 0; i < fmb.size(); ++i) {
            if (fmb_comms[i] != MPI_COMM_NULL) {
                int comm_rank = 0;
                MPI_Comm_rank(fmb_comms[i], &comm_rank);
                auto module = std::make_unique<driver::KynemaFMB>(
                    YAML::LoadFile(fmb[i].as<std::string>()),
                    static_cast<int>(i + 1), comm_rank == 0);
                auto& target = *module;
                sim.register_module(fmb_comms[i], std::move(module));
                sim.set_additional_picard_iterations(target, fmb_picard[i]);
                if (!prescribed_inputs[i].IsNull()) {
                    if (nonlinear < 2)
                        throw std::runtime_error(
                            "Prescribed FMB loads require at least two "
                            "nonlinear iterations");
                    auto& source =
                        sim.register_module_no_tioga<driver::Prescribed>(
                            fmb_comms[i], prescribed_inputs[i]);
                    sim.set_additional_picard_iterations(
                        source, prescribed_picard[i]);
                    sim.connect_modules(
                        target, source,
                        driver::Simulation::ExchangePhase::initialization);
                    sim.connect_modules(source, target);
                }
            }
        }
#endif
        sim.initialize();
        sim.run_timesteps(nonlinear, steps, max_time);
        // Destroy solver instances before finalizing their runtimes or freeing
        // their communicators.
        sim.delete_modules();
    }
#ifdef KYNEMA_DRIVER_ENABLE_SGF
    if (sgf_comm != MPI_COMM_NULL)
        kynema_sgf::ModuleInterface::finalize_runtime();
#endif
#ifdef KYNEMA_DRIVER_ENABLE_UGF
    if (has_ugf) driver::KynemaUGFInterface::finalize();
#endif
#ifdef KYNEMA_DRIVER_ENABLE_FMB
    if (has_fmb && Kokkos::is_initialized()) Kokkos::finalize();
#endif
    if (sgf_comm != MPI_COMM_NULL) MPI_Comm_free(&sgf_comm);
    free_comms(ugf_comms);
    free_comms(fmb_comms);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
#ifdef KYNEMA_DRIVER_ENABLE_ROCM
    hipInit(0);
#endif
    MPI_Init(&argc, &argv);
    int size = 0, rank = 0;
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    try {
        const int result = run(argc, argv, size, rank);
        MPI_Finalize();
        return result;
    } catch (const std::exception& error) {
        std::cerr << "Rank " << rank << ": " << error.what() << std::endl;
        // MPI_Abort can end the run before mpiexec forwards the message
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        MPI_Abort(MPI_COMM_WORLD, 1);
        return 1;
    }
}
