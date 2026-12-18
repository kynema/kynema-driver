#include "Prescribed.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace driver {

PrescribedSource::PrescribedSource(const YAML::Node& input, bool writes_output)
    : m_input(input), m_writes_output(writes_output)
{
    if (input["target_sgf"]) {
        m_label = input["target_sgf"].as<std::string>();
        if (m_label.empty())
            throw std::runtime_error("Prescribed target_sgf is empty");
    }
    if (input["output"]) {
        if (!targets_actuator())
            throw std::runtime_error("Prescribed output requires target_sgf");
        m_output = input["output"].as<std::string>();
        if (m_output.empty())
            throw std::runtime_error("Prescribed output is empty");
    }
}

void PrescribedSource::receive_inputs(const nlohmann::json& data)
{
    if (m_output.empty() || !m_writes_output || !data.contains("actuators"))
        return;
    for (const auto& actuator : data.at("actuators")) {
        if (actuator.at("label") != m_label) continue;
        const auto time = actuator.at("time").get<double>();
        const auto& positions = actuator.at("positions");
        const auto& velocities = actuator.at("velocities");
        const auto& densities = actuator.at("densities");
        std::ofstream file(m_output, std::ios::app);
        for (size_t i = 0; i < positions.size(); ++i) {
            char row[256];
            std::snprintf(
                row, sizeof(row),
                "%.12e,%zu,%.12e,%.12e,%.12e,%.12e,%.12e,%.12e,%.12e\n", time,
                i, positions[i][0].get<double>(), positions[i][1].get<double>(),
                positions[i][2].get<double>(), velocities[i][0].get<double>(),
                velocities[i][1].get<double>(), velocities[i][2].get<double>(),
                densities[i].get<double>());
            file << row;
        }
        if (!file)
            throw std::runtime_error(
                "Prescribed cannot write its output: " + m_output);
    }
}

bool PrescribedSource::prepare()
{
    if (m_initialization.is_null()) return false;
    m_name += "-" + m_initialization.at("provider").get<std::string>();
    m_dt = m_initialization.at("time_step").get<double>();
    m_time = m_initialization.at("time").get<double>();
    m_step = m_initialization.at("step").get<int>();
    m_version = m_initialization.at("version").get<int>();
    if (!std::isfinite(m_time) || m_step < 0)
        throw std::invalid_argument("Invalid prescribed initialization data");
    if (targets_actuator())
        read_actuator_target();
    else
        read_target();
    if (!m_output.empty() && m_writes_output) {
        std::ofstream file(m_output);
        file << "time,point,x,y,z,velocity_x,velocity_y,velocity_z,density\n";
        if (!file)
            throw std::runtime_error(
                "Prescribed cannot write its output: " + m_output);
    }
    m_prepared = true;
    return true;
}

void PrescribedSource::read_target()
{
    m_field = m_initialization.at("field").get<std::string>();
    const auto items = m_initialization.at("items").get<size_t>();
    const auto components = m_initialization.at("components").get<size_t>();
    if (!std::isfinite(m_dt) || m_dt <= 0. || m_field.empty() ||
        m_field == "version" || items == 0 || components == 0)
        throw std::invalid_argument("Invalid prescribed initialization data");
    read_loads(items, components);
}

void PrescribedSource::read_actuator_target()
{
    m_name += "-" + m_label;
    if (m_version != 1 || m_initialization.at("units") != "SI" ||
        m_initialization.at("frame") != "global")
        throw std::invalid_argument(
            "Prescribed does not support this actuator message format");
    const auto& actuators = m_initialization.at("actuators");
    const auto target =
        std::find_if(actuators.begin(), actuators.end(), [&](const auto& item) {
            return item.at("label") == m_label;
        });
    if (target == actuators.end())
        throw std::runtime_error(
            "Prescribed target_sgf is not a coupled actuator: " + m_label);

    if (m_input["series"]) {
        if (m_input["positions"] || m_input["velocity"] || m_input["loads"])
            throw std::runtime_error(
                "A prescribed series replaces positions, velocity and loads");
        read_series(target->at("num_points").get<size_t>());
        m_output_time = m_time;
        series_entry(m_time);
        return;
    }
    const auto positions = m_input["positions"];
    if (!positions || !positions.IsSequence() ||
        positions.size() != target->at("num_points").get<size_t>())
        throw std::runtime_error(
            "Prescribed positions must give one position per actuator point");
    m_positions = positions.as<std::vector<std::array<double, 3>>>();
    if (m_input["velocity"])
        m_velocity = m_input["velocity"].as<std::array<double, 3>>();
    const auto finite = [](const std::array<double, 3>& vector) {
        return std::all_of(vector.begin(), vector.end(), [](double value) {
            return std::isfinite(value);
        });
    };
    if (!finite(m_velocity) ||
        !std::all_of(m_positions.begin(), m_positions.end(), finite))
        throw std::runtime_error(
            "Prescribed positions and velocity must be finite");
    read_loads(m_positions.size(), 3);

    // The initial state, with the loads of the first step
    m_output_time = m_time;
    set_values(m_step + 1);
}

void PrescribedSource::read_series(size_t points)
{
    using List = std::vector<std::vector<std::array<double, 3>>>;
    const auto series = YAML::LoadFile(m_input["series"].as<std::string>());
    m_series_times = series["times"].as<std::vector<double>>();
    m_series_positions = series["positions"].as<List>();
    m_series_forces = series["forces"].as<List>();
    const auto entries = m_series_times.size();
    if (entries == 0 || m_series_positions.size() != entries ||
        m_series_forces.size() != entries)
        throw std::runtime_error(
            "A prescribed series needs as many positions and forces as times");
    for (size_t i = 0; i < entries; ++i) {
        if (!std::isfinite(m_series_times[i]) ||
            (i > 0 && m_series_times[i] <= m_series_times[i - 1]))
            throw std::runtime_error(
                "Prescribed series times must be finite and increase");
        for (const auto* list : {&m_series_positions[i], &m_series_forces[i]}) {
            if (list->size() != points)
                throw std::runtime_error(
                    "A prescribed series needs one position and force per "
                    "actuator point");
            for (const auto& vector : *list)
                for (double value : vector)
                    if (!std::isfinite(value))
                        throw std::runtime_error(
                            "Prescribed series values must be finite");
        }
    }
}

size_t PrescribedSource::series_entry(double time) const
{
    const double tolerance = 1e-6 * m_dt;
    for (size_t i = 0; i < m_series_times.size(); ++i)
        if (std::abs(m_series_times[i] - time) <= tolerance) return i;
    throw std::runtime_error(
        "The prescribed series of " + m_label + " has no entry at time " +
        std::to_string(time));
}

void PrescribedSource::read_loads(size_t items, size_t components)
{
    const char* key = targets_actuator() ? "point" : "node";
    const auto loads = m_input["loads"];
    if (!loads || !loads.IsSequence() || loads.size() == 0)
        throw std::runtime_error(
            "Prescribed loads must be a nonempty sequence");
    for (const auto& entry : loads) {
        const int node = entry[key].as<int>();
        const int step = entry["start_step"].as<int>();
        const auto force = entry["force"].as<std::vector<double>>();
        if (node < 0 || static_cast<size_t>(node) >= items)
            throw std::runtime_error(
                std::string("Prescribed load ") + key + " is out of range");
        if (step < 1)
            throw std::runtime_error(
                "Prescribed start_step must be positive (one-based)");
        if (force.size() != components)
            throw std::runtime_error(
                "Prescribed force component count does not match the target");
        for (double value : force)
            if (!std::isfinite(value))
                throw std::runtime_error("Prescribed forces must be finite");
        for (const auto& load : m_loads)
            if (load.node == static_cast<size_t>(node) &&
                load.start_step == step)
                throw std::runtime_error(
                    std::string("Duplicate prescribed ") + key + "/start_step");
        m_loads.push_back({step, static_cast<size_t>(node), force});
    }
    std::sort(m_loads.begin(), m_loads.end(), [](const Load& a, const Load& b) {
        return a.start_step < b.start_step;
    });
    m_values.assign(items, std::vector<double>(components));
}

nlohmann::json PrescribedSource::outputs() const
{
    if (!targets_actuator())
        return {{"version", m_version}, {m_field, m_values}};
    return actuator_message(true);
}

nlohmann::json PrescribedSource::actuator_message(bool lead) const
{
    nlohmann::json actuator{{"label", m_label}};
    if (m_series_times.empty()) {
        auto positions = m_positions;
        for (auto& position : positions)
            for (size_t i = 0; i < position.size(); ++i)
                position[i] += m_output_time * m_velocity[i];
        actuator["position_time"] = m_output_time;
        actuator["positions"] = positions;
        actuator["force_time"] = m_output_time;
        actuator["forces"] = m_values;
    } else {
        // Positions one step ahead, where the series has them, so that the
        // target has the positions at both ends of its next step
        const auto now = series_entry(m_output_time);
        const auto ahead =
            lead ? std::min(now + 1, m_series_times.size() - 1) : now;
        actuator["position_time"] = m_series_times[ahead];
        actuator["positions"] = m_series_positions[ahead];
        actuator["force_time"] = m_series_times[now];
        actuator["forces"] = m_series_forces[now];
    }
    return {
        {"version", m_version},
        {"units", "SI"},
        {"frame", "global"},
        {"actuators", nlohmann::json::array({actuator})}};
}

nlohmann::json PrescribedSource::initialization_data() const
{
    if (!targets_actuator() || !m_prepared) return nullptr;
    return actuator_message(false);
}

void PrescribedSource::set_values(int step)
{
    for (auto& values : m_values) std::fill(values.begin(), values.end(), 0.);
    for (const auto& load : m_loads) {
        if (load.start_step > step) break;
        m_values[load.node] = load.force;
    }
}

void PrescribedSource::calculate_outputs(std::size_t)
{
    if (targets_actuator()) {
        // State at the end of this step, where the next one starts
        m_output_time = m_time + m_dt;
        if (m_series_times.empty()) set_values(m_step + 2);
    } else {
        set_values(m_step + 1);
    }
}

double PrescribedSource::get_timestep_size() const
{
    // An actuator schedule works with any timestep size
    return targets_actuator() ? std::numeric_limits<double>::max() : m_dt;
}

void PrescribedSource::set_timestep_size(double dt)
{
    if (targets_actuator())
        m_dt = dt;
    else if (dt != m_dt)
        throw std::runtime_error(
            "Prescribed module requires its target timestep");
}

void PrescribedSource::finalize_time_step()
{
    ++m_step;
    m_time += m_dt;
}

} // namespace driver
