#include "pch.h"

#include "Engine/Animation/Scene/AnimationSkinAllocation.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /**
     * @class AnimationSkinAllocationRegistrySubsystem
     * @brief 칸 번호 목록입니다(엔진 서비스 범위가 소유한다 — 컴포넌트 기본값 객체보다 오래 산다). 놓은 번호를 먼저 다시 준다.
     * @details 이 TU 의 `AnimationSkinAllocation` 만 만진다. 헤더에 두면 스킨 칸 헤더를 읽는 렌더러 TU 가 모두 잠금 · 서브시스템 헤더를 읽는다(`FrameFogVolumeSubsystem` 과 같은 자리).
     */
    class AnimationSkinAllocationRegistrySubsystem final : public Subsystem
    {
    public:
        spin_lock                                           _spinLock;
        IDAllocator<uint32, IDPolicy::Reuse> _slotAllocator SW_GUARDED_BY( _spinLock ){};
        vector<uint32> _listGeneration                      SW_GUARDED_BY( _spinLock ){}; ///< 칸 번호 → 세대(놓을 때 올린다). 크기가 다음 새 번호다

        SW_SUBSYSTEM_NAME( "AnimationSkinAllocationRegistrySubsystem", MemoryTag::Animation );

        SW_SUBSYSTEM_SLOT( AnimationSkinAllocationRegistrySubsystem, Required, HostOnly );
    };

    AnimationSkinAllocation::AnimationSkinAllocation()
    {
        AnimationSkinAllocationRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<AnimationSkinAllocationRegistrySubsystem>();
        scoped_lock<spin_lock>                    lock{ registry._spinLock };
        _slot = registry._slotAllocator.reserve( registry._listGeneration );
        if ( _slot == registry._listGeneration.size() )
            registry._listGeneration.push_back( 0 );
        _generation = registry._listGeneration[_slot];
    }

    AnimationSkinAllocation::~AnimationSkinAllocation()
    {
        AnimationSkinAllocationRegistrySubsystem& registry = engine::EngineScopeUtil::getSubsystem<AnimationSkinAllocationRegistrySubsystem>();
        scoped_lock<spin_lock>                    lock{ registry._spinLock };
        ++registry._listGeneration[_slot];     // 다음 주인은 새 세대다
        registry._slotAllocator.push( _slot ); // 이중 반납은 소멸자가 한 번뿐이라 없다
    }

    SW_ENGINE_SUBSYSTEM_SLOT( AnimationSkinAllocationRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( AnimationSkinAllocationRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
