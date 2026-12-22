#include "pch.h"

#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( ProfileStatGroup::getEntries, const ProfileStatGroup, "ProfileStatGroup", RegistrationOrder::Insertion )

    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kSceneService, SceneService, ProfileDevice::CPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUPass, GPUPass, ProfileDevice::GPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUFrame, GPUFrame, ProfileDevice::GPU );
    SW_DEFINE_PROFILE_STAT_GROUP( ProfileStatGroup::kGPUCompute, GPUCompute, ProfileDevice::GPU );
} // namespace sw
