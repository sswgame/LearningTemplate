#include "pch.h"

#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( ProfileStatGroup::getEntries, RegistrationList<const ProfileStatGroup>, RegistrationOrder::Insertion )

    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kSceneService, SceneService, ProcessorType::CPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUPass, GPUPass, ProcessorType::GPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUFrame, GPUFrame, ProcessorType::GPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUCompute, GPUCompute, ProcessorType::GPU );
} // namespace sw
