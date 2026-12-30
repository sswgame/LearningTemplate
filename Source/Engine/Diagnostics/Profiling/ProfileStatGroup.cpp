#include "pch.h"

#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( ProfileStatGroup::getEntries, RegistrationList<const ProfileStatGroup>, RegistrationOrder::Insertion )

    ProfileStatGroup::ProfileStatGroup( const utf8* pName, ProcessorType device, source_location site ) noexcept
        : _pName{ pName }
        , _device{ device }
        , _autoRegister{ this, site }
    {
    }

    const ProfileStatGroup ProfileStatGroup::kSceneService{ "SceneService", ProcessorType::CPU };
    const ProfileStatGroup ProfileStatGroup::kGPUPass{ "GPUPass", ProcessorType::GPU };
    const ProfileStatGroup ProfileStatGroup::kGPUFrame{ "GPUFrame", ProcessorType::GPU };
    const ProfileStatGroup ProfileStatGroup::kGPUCompute{ "GPUCompute", ProcessorType::GPU };
} // namespace sw
