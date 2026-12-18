#ifndef KYNEMASGF_H
#define KYNEMASGF_H

#include "CfdModuleAdapter.h"
#include "src/ModuleInterface.H"

namespace driver {

template <>
struct ModuleAdapterTraits<kynema_sgf::ModuleInterface>
{
    static bool
    is_fixed_timestep_size(const kynema_sgf::ModuleInterface& module)
    {
        return module.is_fixed_timestep_size();
    }

    static PreparationStage prepare(
        kynema_sgf::ModuleInterface& module, const PreparationContext& context)
    {
        if (context.stage == PreparationStage::pending) {
            module.initialize_mesh(context.use_overset);
            return PreparationStage::mesh_ready;
        }
        if (context.stage == PreparationStage::mesh_ready &&
            context.meshes_ready)
            return PreparationStage::exchange_ready;
        // The initial solution needs the points of coupled actuators
        if (context.stage == PreparationStage::exchange_ready &&
            context.solution_exchanged && !module.needs_coupling_data()) {
            module.prepare();
            return PreparationStage::complete;
        }
        return context.stage;
    }
};

using KynemaSGF = CfdModuleAdapter<kynema_sgf::ModuleInterface, true>;

} // namespace driver

#endif
