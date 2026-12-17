#include "src/Simulation.h"
#ifdef KYNEMA_DRIVER_ENABLE_SGF
#include "src/modules/KynemaSGF.h"
#endif

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Phase = driver::Simulation::ExchangePhase;

void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

class TestModule : public driver::Module
{
public:
    explicit TestModule(std::string name) : m_name(std::move(name)) {}

    std::vector<std::string> log;
    bool waits{false};
    int steps{0};

    bool is_fixed_timestep_size() override { return true; }
    int time_index() override { return steps; }
    driver::PreparationStage
    prepare(const driver::PreparationContext& context) override
    {
        return waits ? context.stage : driver::PreparationStage::complete;
    }
    double get_time() override { return steps; }
    double get_timestep_size() override { return 1.; }
    void set_timestep_size(double) override {}
    void additional_picard_iterations(int) override {}
    void finalize_time_step() override
    {
        log.push_back("finalize");
        ++steps;
    }
    void dump_simulation_time() override {}
    void set_inputs(std::size_t) override {}
    void predict_inputs(std::size_t) override {}
    void reset_states() override {}
    void advance_states(std::size_t i) override
    {
        log.push_back("advance" + std::to_string(i));
    }
    void calculate_outputs(std::size_t) override {}
    nlohmann::json initialization_data() const override { return m_name; }
    void receive_initialization_data(const nlohmann::json& data) override
    {
        log.push_back("init-" + data.get<std::string>());
        waits = false;
    }
    nlohmann::json outputs() const override
    {
        return m_name + std::to_string(m_received);
    }
    void receive_inputs(const nlohmann::json& data) override
    {
        log.push_back(data.get<std::string>());
        ++m_received;
    }

private:
    std::string m_name;
    //! Part of the output, to tell an answer from older data
    int m_received{0};
};

// Several sources for one module, and the time of every delivery
void test_phases()
{
    driver::Simulation sim(MPI_COMM_WORLD);
    auto add = [&](const char* name) -> TestModule& {
        return sim.register_module_no_tioga<TestModule>(MPI_COMM_WORLD, name);
    };
    auto& target = add("t");
    auto& a = add("a");
    auto& b = add("b");
    target.waits = true;
    sim.connect_modules(a, target, Phase::initialization);
    sim.connect_modules(b, target, Phase::initialization);
    sim.connect_modules(a, target);
    sim.connect_modules(b, target, Phase::end_of_step);
    // a gets data and answers within one exchange
    sim.connect_modules(target, a, Phase::end_of_step);
    sim.connect_modules(a, target, Phase::end_of_step);
    bool refused = false;
    try {
        sim.connect_modules(a, target);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    require(refused, "A repeated connection was accepted");

    sim.initialize();
    sim.run_timesteps(2, 1);
    const std::vector<std::string> expected{
        "init-a", "init-b",   "b0", "a1", "advance0",
        "a1",     "advance1", "b0", "a2", "finalize"};
    require(target.log == expected, "Unexpected exchange order");
    const std::vector<std::string> expected_a{
        "t1", "advance0", "advance1", "t4", "finalize"};
    require(a.log == expected_a, "Unexpected exchange order of the source");
}

#ifdef KYNEMA_DRIVER_ENABLE_SGF
// Computes drag from the velocities of SGF, as a turbine module would
class DragModule final : public driver::Module
{
public:
    explicit DragModule(double dt) : m_dt(dt) {}

    static constexpr double area = 2.;
    //! Speed at the point and its time, in the order received
    std::vector<std::array<double, 2>> samples;

    bool is_fixed_timestep_size() override { return true; }
    int time_index() override { return m_step; }
    driver::PreparationStage prepare(const driver::PreparationContext&) override
    {
        return driver::PreparationStage::complete;
    }
    double get_time() override { return m_step * m_dt; }
    double get_timestep_size() override { return m_dt; }
    void set_timestep_size(double) override {}
    void additional_picard_iterations(int) override {}
    void finalize_time_step() override { ++m_step; }
    void dump_simulation_time() override {}
    void set_inputs(std::size_t) override {}
    void predict_inputs(std::size_t) override {}
    void reset_states() override {}
    void advance_states(std::size_t) override {}
    void calculate_outputs(std::size_t) override {}

    nlohmann::json initialization_data() const override
    {
        return message({{"position_time", 0.}});
    }
    void receive_inputs(const nlohmann::json& data) override
    {
        const auto& item = data.at("actuators").at(0);
        const auto velocity =
            item.at("velocities").at(0).get<std::array<double, 3>>();
        const double density = item.at("densities").at(0).get<double>();
        const double speed = std::hypot(velocity[0], velocity[1], velocity[2]);
        m_time = item.at("time").get<double>();
        samples.push_back({speed, m_time});
        for (int i = 0; i < 3; ++i)
            m_force[i] = 0.5 * density * area * speed * velocity[i];
    }
    nlohmann::json outputs() const override
    {
        return message(
            {{"position_time", m_time},
             {"force_time", m_time},
             {"forces", nlohmann::json::array({m_force})}});
    }

private:
    static nlohmann::json message(nlohmann::json item)
    {
        item["label"] = "T1";
        item["positions"] =
            nlohmann::json::array({std::array<double, 3>{8., 8., 8.}});
        return {{"version", 1}, {"actuators", nlohmann::json::array({item})}};
    }

    double m_dt;
    int m_step{0};
    double m_time{0.};
    std::array<double, 3> m_force{};
};

// Speeds at the point after every step, and the number of exchanges in a step
std::vector<double>
run_two_way(const int nonlinear_its, const int picard_its, const int steps)
{
    const double dt = 0.1;
    driver::Simulation sim(MPI_COMM_WORLD);
    auto& drag = sim.register_module_no_tioga<DragModule>(MPI_COMM_WORLD, dt);
    auto& sgf = sim.register_module<driver::KynemaSGF>(
        MPI_COMM_WORLD, std::vector<std::string>{}, std::vector<std::string>{});
    sim.set_additional_picard_iterations(sgf, picard_its);
    sim.connect_modules(drag, sgf, Phase::initialization);
    for (const auto phase : {Phase::timestep, Phase::end_of_step}) {
        // Velocities first, so that the answer has their time
        sim.connect_modules(sgf, drag, phase);
        sim.connect_modules(drag, sgf, phase);
    }
    sim.initialize();
    sim.run_timesteps(nonlinear_its, steps);

    const auto& samples = drag.samples;
    require(
        samples.size() == static_cast<size_t>(steps * nonlinear_its + 1),
        "Unexpected number of exchanges");
    std::vector<double> speeds;
    for (int i = 0; i <= steps; ++i) {
        const auto& sample = samples[i * nonlinear_its];
        require(
            std::abs(sample[1] - i * dt) < 1e-5,
            "Velocities are not of the end of the step");
        speeds.push_back(sample[0]);
    }
    require(std::abs(speeds[0] - 1.) < 1e-5, "Unexpected initial velocity");
    // The drag slows down the flow
    for (int i = 1; i <= steps; ++i)
        require(
            speeds[i] < speeds[i - 1] && speeds[i] > 0.,
            "The drag does not slow down the flow");
    sim.delete_modules();
    return speeds;
}

void test_two_way()
{
    kynema_sgf::ModuleInterface::initialize_runtime(
        MPI_COMM_WORLD, "two-way.inp");
    const auto speeds = run_two_way(1, 0, 10);
    // Without pressure and advection, over the first step: force times the
    // peak of the Gaussian. The pressure takes up part of it.
    const double peak = 0.17958712212516656 * 0.5 * DragModule::area * 0.1;
    const double change = speeds[0] - speeds[1];
    require(
        change > 0.3 * peak && change < peak,
        "The drag has an unexpected size");

    // Repeated iterations converge to one solution
    const int steps = 3;
    std::vector<double> last;
    for (const int its : {1, 2, 3, 4, 8})
        last.push_back(run_two_way(its, 0, steps).back());
    std::vector<double> error;
    for (size_t i = 0; i + 1 < last.size(); ++i)
        error.push_back(std::abs(last[i] - last.back()));
    int rank = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    if (rank == 0)
        for (size_t i = 0; i < error.size(); ++i)
            std::cout << "Error with " << i + 1 << " iterations: " << error[i]
                      << '\n';
    require(error[0] > 1e-6, "Iterations do not change the solution");
    for (size_t i = 1; i < error.size(); ++i)
        require(
            error[i] < 0.5 * error[i - 1] + 1e-9, "Iterations do not converge");

    // Corrections change the solution too
    require(
        std::abs(run_two_way(1, 2, steps).back() - last[0]) > 1e-9,
        "Additional Picard iterations do nothing");
    kynema_sgf::ModuleInterface::finalize_runtime();
}
#endif

} // namespace

int main(int argc, char** argv)
{
    MPI_Init(&argc, &argv);
    try {
        test_phases();
#ifdef KYNEMA_DRIVER_ENABLE_SGF
        test_two_way();
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
    MPI_Finalize();
}
