#include "pch.h"

#include "Engine/Animation/Scene/AnimationSkinSlot.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    /**
     * @class AnimationSkinSlotRegistrySubsystem
     * @brief 칸 번호 목록입니다(엔진 서비스 범위가 소유한다 — 컴포넌트 기본값 객체보다 오래 산다). 놓은 번호를 먼저 다시 준다.
     * @details 이 TU 의 `AnimationSkinSlot` 만 만진다. 헤더에 두면 스킨 칸 헤더를 읽는 렌더러 TU 가 모두 잠금 · 서브시스템 헤더를 읽는다(`FrameFogVolumeSubsystem` 과 같은 자리).
     */
    class AnimationSkinSlotRegistrySubsystem final : public Subsystem
    {
    public:
        SpinLock                       _spinLock;
        vector<uint32> _listFree       SW_GUARDED_BY( _spinLock ){};
        vector<uint32> _listGeneration SW_GUARDED_BY( _spinLock ){}; ///< 칸 번호 → 세대(놓을 때 올린다)
        uint32 _nextSlot               SW_GUARDED_BY( _spinLock ){ 0 };

        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::Animation; ///< 할당 용도(`Subsystem::getSubsystemMemoryTag`)
        static constexpr const utf8* kSubsystemName      = "AnimationSkinSlotRegistrySubsystem";

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        SW_SUBSYSTEM_SLOT( AnimationSkinSlotRegistrySubsystem, Required );
    };

    AnimationSkinSlot::AnimationSkinSlot()
    {
        AnimationSkinSlotRegistrySubsystem& registry = engine::getSubsystem<AnimationSkinSlotRegistrySubsystem>();
        ScopedLock<SpinLock>                lock{ registry._spinLock };
        if ( registry._listFree.empty() )
        {
            _slot = registry._nextSlot++;
            registry._listGeneration.push_back( 0 );
        }
        else
        {
            _slot = registry._listFree.back();
            registry._listFree.pop_back();
        }
        _generation = registry._listGeneration[_slot];
    }

    AnimationSkinSlot::~AnimationSkinSlot()
    {
        AnimationSkinSlotRegistrySubsystem& registry = engine::getSubsystem<AnimationSkinSlotRegistrySubsystem>();
        ScopedLock<SpinLock>                lock{ registry._spinLock };
        ++registry._listGeneration[_slot]; // 다음 주인은 새 세대다
        registry._listFree.push_back( _slot );
    }

    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AnimationSkinSlotRegistrySubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( AnimationSkinSlotRegistrySubsystem ) );
} // namespace sw
