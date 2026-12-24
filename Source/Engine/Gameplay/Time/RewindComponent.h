/**
 * @file RewindComponent.h
 * @brief 이 오브젝트의 지난 상태를 기록해 두고, 시계 배속이 음수면 거슬러 읽는 컴포넌트입니다.
 * @details 브레이드 · 프린스 오브 페르시아의 되감기 자리입니다. 시뮬레이션을 거꾸로 계산하지 않고 기록을 되살립니다.
 *          기록하는 것은 이 컴포넌트를 붙인 오브젝트의 루트 트랜스폼과, 상태 코덱이 있는 컴포넌트(애니메이터 · 시퀀서 · 강체 …)의 상태입니다.
 *          붙이지 않은 것(플레이어 · 아이템 · 보상)은 되감기지 않고, 그동안 생기거나 없어진 오브젝트도 되돌리지 않습니다.
 *          파티클은 앞 단계를 다시 만들어 거슬러 가고(`VFXEmitterClock::rewind`) 소리는 거꾸로 재생됩니다. 네트워크에서는 권한을 가진 쪽(서버)만 되감습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Gameplay/Time/RewindHistory.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 되감긴 자리를 되감기지 않는 물체가 차지하고 있을 때의 규칙입니다(부분 되감기). */
    ENUM()
    enum class RewindBlockRule : uint8
    {
        PushThrough = 0, ///< 그대로 되살린다(겹친 물체는 물리가 밀어낸다)
        Wait             ///< 비킬 때까지 기다린다(기록을 쓰지 않는다 — 브레이드의 되감기 면역 물체가 장애물로 남는 자리)
    };

    /**
     * @class RewindComponent
     * @brief 자기 시계로 흐른 시간마다 상태를 기록하고, 되감을 시간이 있으면 그만큼 거슬러 되살립니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Rewind", Tooltip = "Records this object's state and plays it backwards while its clock scale is negative", Meta = "Icon=Sequence" )
    class SW_API RewindComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 이번 프레임의 물리 · 포즈가 나온 뒤에 기록한다

        explicit RewindComponent( GameObject& owner );
        ~RewindComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        void onStateApplied( bool bRestored ) override;

        /** @brief 지금 되감을 수 있는 시간(초)입니다. */
        FUNCTION( Watch = "Rewind.RecordedSeconds", Tooltip = "Seconds that can be rewound right now" )
        float32 getElapsedRecordedSeconds() const { return _recordedTime.toSecondsFloat32(); }

        /** @brief 막힘 규칙을 정합니다. */
        void setBlockRule( RewindBlockRule rule ) { _blockRule = rule; }
        /** @brief 되감기 예산(객체 시계)을 정합니다. 0 이면 한도가 없습니다. */
        void setRewindBudget( Duration budget ) { _rewindBudget = budget; }

    private:
        /** @brief 이번 프레임 몫을 기록하거나 되감습니다(틱 뒤, 게임 스레드). */
        void advance( Duration delta, Duration rewound );
        /** @brief 지금 상태를 프레임 바이트로 뜹니다. 못 뜨면 false 입니다. */
        [[nodiscard]] bool captureFrame( vector<uint8>& outFrame ) const;
        /** @brief 프레임 바이트의 상태를 오브젝트에 되살립니다. */
        void applyFrame( const vector<uint8>& frame );
        void clearHistory();
        /** @brief 막힘 규칙이 `Wait` 이고 @p frame 의 자리를 되감기지 않는 물체가 차지하고 있으면 true 입니다. */
        bool isBlocked( const vector<uint8>& frame ) const;

    private:
        PROPERTY( Category = "Rewind", Min = 0, Tooltip = "Length of history kept (object clock)", Units = s )
        Duration _historyLength{ Duration::fromSeconds( 10 ) };
        PROPERTY( Category = "Rewind", Min = 1, Tooltip = "Memory cap of the history; the oldest frames are dropped first" )
        int32 _maxKilobytes{ 256 };
        PROPERTY( Category = "Rewind", Min = 0.001, Tooltip = "Time between recorded frames", Units = s )
        Duration _recordInterval{ Duration::fromMilliseconds( 50 ) };
        PROPERTY( Category = "Rewind", Tooltip = "What to do when an object that does not rewind occupies the recorded pose" )
        RewindBlockRule _blockRule{ RewindBlockRule::PushThrough };
        PROPERTY( Category = "Rewind", Min = 0, Tooltip = "Rewind time that can be spent, refilled by playing forward; 0 means unlimited", Units = s )
        Duration _rewindBudget{}; ///< 프린스 오브 페르시아의 모래 탱크

        PROPERTY( Transient )
        Duration _spentBudget{};
        PROPERTY( Transient )
        RewindHistory      _history{};
        GameObjectManager* _pManager{ nullptr };
        PROPERTY( Transient )
        Duration _sinceRecord{}; ///< 마지막 기록 뒤에 흐른 시간
        PROPERTY( Transient )
        Duration _pendingRewind{}; ///< 아직 쓰지 않은 되감을 시간
        PROPERTY( Transient )
        Duration _recordedTime{};
        PROPERTY( Transient )
        Duration _tickDelta{}; ///< 이번 틱이 흐른 시간(틱 뒤 일이 읽는다)
        PROPERTY( Transient )
        Duration _tickRewound{}; ///< 이번 틱이 되감을 시간(틱 뒤 일이 읽는다)
        PROPERTY( Transient, ReadOnly, Watch = "Rewind.RestoredFrames", Tooltip = "Times a recorded frame was restored since play began" )
        int32 _restoredFrameCount{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "Rewind.BlockedSteps", Tooltip = "Rewind steps held back by an obstacle since play began" )
        int32 _blockedCount{ 0 };
    };
} // namespace sw
