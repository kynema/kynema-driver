#ifndef DRIVER_PRESCRIBED_H
#define DRIVER_PRESCRIBED_H

#include <array>
#include <string>
#include <vector>
#include <yaml-cpp/yaml.h>

#include "ModuleAdapter.h"

namespace driver {

//! Forces from a schedule, for a module that describes itself with
//! initialization JSON. The target is the nodes of a structure (target_fmb) or
//! the points of a coupled SGF actuator (target_sgf: label). For an actuator,
//! the positions are prescribed too, and the messages carry their time. They
//! come from a schedule of loads on points that move with one velocity, or from
//! a series: a file with the positions and forces at the time of every step.
class PrescribedSource
{
public:
    //! writes_output: whether this rank writes the output file, if any
    explicit PrescribedSource(
        const YAML::Node& input, bool writes_output = true);
    int time_index() const { return m_step; }
    std::string identifier() const { return m_name; }
    nlohmann::json outputs() const;

    bool prepare();
    //! Initial state for an actuator; null until prepared
    nlohmann::json initialization_data() const;
    void receive_initialization_data(const nlohmann::json& data)
    {
        m_initialization = data;
    }
    //! Appends the fluid state at the points of the actuator to the output
    void receive_inputs(const nlohmann::json& data);
    double get_time() const { return m_time; }
    double get_timestep_size() const;
    void set_timestep_size(double dt);
    void set_inputs(std::size_t) {}
    void predict_inputs(std::size_t) {}
    void reset_states() {}
    void advance_states(std::size_t) {}
    void calculate_outputs(std::size_t);
    void additional_picard_iterations(int) {}
    void finalize_time_step();
    void dump_simulation_time() {}

private:
    struct Load
    {
        int start_step;
        size_t node;
        std::vector<double> force;
    };

    bool targets_actuator() const { return !m_label.empty(); }
    void read_target();
    void read_actuator_target();
    void read_series(size_t points);
    //! Entry of the series at a time
    size_t series_entry(double time) const;
    nlohmann::json actuator_message(bool lead) const;
    void read_loads(size_t items, size_t components);
    //! Loads that act in a step (one-based)
    void set_values(int step);

    YAML::Node m_input;
    nlohmann::json m_initialization;
    std::string m_name{"Prescribed"};
    std::string m_field;
    int m_version{0};
    double m_dt{0.};
    double m_time{0.};
    int m_step{0};
    std::vector<Load> m_loads;
    std::vector<std::vector<double>> m_values;

    // Actuator target only
    std::string m_label;
    //! Positions at time zero and the velocity of all points
    std::vector<std::array<double, 3>> m_positions;
    std::array<double, 3> m_velocity{};
    //! Series: the state at each of these times
    std::vector<double> m_series_times;
    std::vector<std::vector<std::array<double, 3>>> m_series_positions;
    std::vector<std::vector<std::array<double, 3>>> m_series_forces;
    //! Time of the current outputs
    double m_output_time{0.};
    bool m_prepared{false};
    //! File for the data that the actuator sends; empty for none
    std::string m_output;
    bool m_writes_output{true};
};

template <>
struct ModuleAdapterTraits<PrescribedSource>
{
    static bool is_fixed_timestep_size(const PrescribedSource&) { return true; }

    static PreparationStage
    prepare(PrescribedSource& source, const PreparationContext& context)
    {
        return source.prepare() ? PreparationStage::complete : context.stage;
    }
};

using Prescribed = ModuleAdapter<PrescribedSource>;

} // namespace driver
#endif
