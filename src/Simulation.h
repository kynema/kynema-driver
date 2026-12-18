#ifndef DRIVER_SIMULATION_H
#define DRIVER_SIMULATION_H
#include "mpi.h"
#include "tioga.h"
#include "Module.h"
#include "ParallelPrinter.h"
#include "Timers.h"
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace TIOGA {
class tioga;
}

namespace driver {

class Simulation
{
public:
    //! When a connection delivers JSON.
    //! - initialization: once, the first non-null initialization_data()
    //! - timestep: outputs() after every nonlinear iteration but the last, for
    //!   use in the next iteration
    //! - end_of_step: outputs() once before the first timestep, then at the
    //!   end of every timestep before finalize_time_step()
    enum class ExchangePhase { initialization, timestep, end_of_step };

private:
    struct RegisteredModule
    {
        std::unique_ptr<Module> instance;
        MPI_Comm comm;
        int additional_picard_iterations{0};
        PreparationStage preparation_stage{PreparationStage::pending};
        Timers timers{
            {"Pre", "PreConn", "PostConn", "Register", "Update", "Post",
             "SetInputs", "PredictInputs", "ResetStates", "AdvanceStates",
             "CalculateOutputs", "AdditionalPicardIterations"}};

        Module* operator->() const { return instance.get(); }

        template <class Action>
        auto timed(const char* name, Action action, bool increment = false)
        {
            timers.tick(name, increment);
            if constexpr (std::is_void_v<std::invoke_result_t<Action>>) {
                action();
                timers.tock(name);
            } else {
                auto result = action();
                timers.tock(name);
                return result;
            }
        }
    };

    struct Connection
    {
        const Module* source;
        Module* target;
        ExchangePhase phase;
        //! Initialization data are sent once
        bool delivered{false};
    };

    //! World communicator instance
    MPI_Comm m_comm;
    //! Active modules and their driver-side runtime data
    std::vector<RegisteredModule> m_modules;
    //! JSON connections, served in the order they were made
    std::vector<Connection> m_connections;
    //! Flag indicating whether a background-only CFD module is active
    bool m_has_background_only{false};
    //! Flag indicating whether a generic CFD module is active
    bool m_has_generic_cfd{false};
    bool m_use_overset{false};
    //! Interval for overset updates during timestepping
    int m_overset_update_interval{100000000};
    //! Last timestep run during this simulation
    int m_last_timestep{0};
    //! Flag indicating whether all modules use fixed dt. If any module uses
    //! adaptive dt, then this flag will be false
    bool m_fixed_dt{true};
    //! Flag indicating whether initialization tasks have been performed
    bool m_initialized{false};
    //! Flag indicating if complementary comms have been initialized
    bool m_complementary_comm_initialized{false};
    //! Flag for holemap algorithm
    bool m_is_adaptive_holemap_alg{false};
    //! Number of composite bodies
    int m_num_composite_bodies{0};
    //! Tioga instance
    TIOGA::tioga m_tg;
    //! Determine background-only and generic CFD module types
    void check_module_types();
    void prepare_modules();
    //! Deliver the current outputs of every connection of this phase
    void exchange_json(ExchangePhase phase);
    //! Determine if we should update connectivity during time integration
    void determine_overset_interval();
    //! Return True if connectivity must be updated at a given timestep
    bool do_connectivity(const int tstep);
    //! Parallel printer utility
    ParallelPrinter m_printer;
    //! Timer names
    const std::vector<std::string> m_names_exa{"TimeStep"};
    const std::vector<std::string> m_names_tg{"Connectivity", "SolExchange"};
    //! Timer
    Timers m_timers_kyn;
    Timers m_timers_tg;

public:
    Simulation(MPI_Comm comm);
    ~Simulation();

    //! The caller keeps the module communicator alive until module deletion.
    void register_module(MPI_Comm comm, std::unique_ptr<Module> module)
    {
        if (!module)
            throw std::invalid_argument("Cannot register a null module");
        if (comm == MPI_COMM_NULL)
            throw std::invalid_argument(
                "Cannot register a module with MPI_COMM_NULL");
        m_modules.push_back({std::move(module), comm});
    }

    //! Register a Tioga-backed module and return it for optional JSON
    //! connections.
    template <class ModuleType, class... Args>
    ModuleType& register_module(MPI_Comm comm, Args&&... args)
    {
        auto module =
            std::make_unique<ModuleType>(std::forward<Args>(args)..., m_tg);
        auto& result = *module;
        register_module(comm, std::move(module));
        return result;
    }

    //! Register a module without Tioga (for standalone modules like FMB)
    template <class ModuleType, class... Args>
    ModuleType& register_module_no_tioga(MPI_Comm comm, Args&&... args)
    {
        auto module = std::make_unique<ModuleType>(std::forward<Args>(args)...);
        auto& result = *module;
        register_module(comm, std::move(module));
        return result;
    }

    //! Delete modules
    void delete_modules()
    {
        m_connections.clear();
        for (auto& module : m_modules) {
            module.instance.reset();
        }
        m_modules.clear();
    }

    //! Initialize all modules
    void initialize();

    //! Connect a JSON output to a module on the same ranks, independently of
    //! Tioga. A module may have several sources; it then gets one message from
    //! each. Connections deliver in the order they are made, each reading
    //! outputs() just before delivery, so a module that answers in
    //! receive_inputs() sends its answer in the same exchange if its own
    //! connection is made later.
    void connect_modules(
        const Module& source,
        const Module& target,
        ExchangePhase phase = ExchangePhase::timestep);

    //! Set the number of local corrections for a registered module.
    void set_additional_picard_iterations(const Module& module, int count);

    //! Determine field, fringe, hole information
    void perform_overset_connectivity();

    //! Exchange solution between modules
    void exchange_solution(const bool increment_time = false);

    //! Run prescribed number of timesteps
    void run_timesteps(
        const int nonlinear_its = 1,
        const int nsteps = 1,
        const double max_time = -1.);

    //! Print something
    void echo(const std::string& out) { m_printer.echo(out); }

    //! track detailed timing and print to file
    void print_timing(const int nt);

    //! track memory usage and print to file
    long mem_usage_all(const int step);

    void set_holemap_alg(bool alg)
    {
        m_is_adaptive_holemap_alg = alg;
        if (m_is_adaptive_holemap_alg) m_tg.setHoleMapAlgorithm(1);
    }

    void set_composite_num(const int num_composite)
    {
        m_num_composite_bodies = num_composite;
        m_tg.setNumCompositeBodies(num_composite);
    }

    void set_composite_body(
        int body_index,
        const int num_body_tags,
        std::vector<int> bodytags,
        std::vector<int> dominance_tags,
        const double search_tol)
    {
        if (m_is_adaptive_holemap_alg) {
            m_tg.registerCompositeBody(
                (body_index + 1), num_body_tags, bodytags.data(),
                dominance_tags.data(), search_tol);
        } else {
            throw std::runtime_error(
                "The composite body feature requires the use of adaptive "
                "holemap");
        }
    }
};

} // namespace driver
#endif /* DRIVER_SIMULATION_H */
