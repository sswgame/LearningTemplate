/**
 * @file RewindComponent.h
 * @brief 이 오브젝트의 지난 상태를 기록해 두고, 시계 배속이 음수면 거슬러 읽는 컴포넌트입니다.
 * @details 브레이드 · 프린스 오브 페르시아의 되감기 자리입니다. 시뮬레이션을 거꾸로 계산하지 않고 기록을 되살립니다.
 *          기록하는 것은 이 컴포넌트를 붙인 오브젝트의 루트 트랜스폼과, 상태 코덱이 있는 컴포넌트(애니메이터 · 시퀀서 · 강체 …)의 상태입니다.
 *          `_bUndoDestroy` 면 모든 컴포넌트(시계 · 자신 · 파생 제외)의 저장하는 PROPERTY 도 기록합니다(코덱이 없는 컴포넌트의 값이 빠지지 않게).
 *          붙이지 않은 것(플레이어 · 아이템 · 보상)은 되감기지 않습니다. 생성 · 파괴는 데이터로 켠 오브젝트만 되돌립니다: `_bUndoDestroy` 는 게임플레이의 파괴(`destroyGameObject`)
 *          를 받아 기록 길이만큼 꺼 둔 채 남기고, `_bUndoSpawn` 은 태어난 때보다 앞으로 되감으면 지웁니다.
 *          파티클은 앞 단계를 다시 만들어 거슬러 가고(`VFXEmitterClock::rewind`) 소리는 거꾸로 재생됩니다. 네트워크에서는 권한을 가진 쪽(서버)만 되감습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Time/RewindHistory.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/IDestroyHandler.h"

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

        static constexpr bool      kStateBytesRoot = true;
        static constexpr TickGroup kTickGroup      = TickGroup::PostUpdate; ///< 이번 프레임의 물리 · 포즈가 나온 뒤에 기록한다

        explicit RewindComponent( GameObject& owner );
        ~RewindComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        void onStateApplied( bool bRestored ) override;
        /** @brief 세이브 · 스트리밍이 싣는 상태(꺼 둔 채인지)입니다. 읽히면 `onStateApplied` 가 불려 "되살린 오브젝트" 를 안다. */
        SW_DECLARE_STATE_IO_IN_PLACE();

        /** @brief 지금 되감을 수 있는 시간(초)입니다. */
        FUNCTION( Watch = "Rewind.RecordedSeconds", Tooltip = "Seconds that can be rewound right now" )
        float32 getElapsedRecordedSeconds() const { return _recordedTime.toSecondsFloat32(); }

        /** @brief 막힘 규칙을 정합니다. */
        void setBlockRule( RewindBlockRule rule ) { _blockRule = rule; }
        /** @brief 되감기 예산(객체 시계)을 정합니다. 0 이면 한도가 없습니다. */
        void setRewindBudget( Duration budget ) { _rewindBudget = budget; }
        /** @brief 파괴 · 생성 되돌리기를 켭니다. */
        void setUndoLifetime( bool bUndoDestroy, bool bUndoSpawn )
        {
            _bUndoDestroy = bUndoDestroy ? SW_TRUE : SW_FALSE;
            _bUndoSpawn   = bUndoSpawn ? SW_TRUE : SW_FALSE;
        }
        /** @brief 파괴를 받아 꺼 둔 채 남아 있으면 true 입니다. */
        bool isRetired() const { return _bRetired == SW_TRUE; }
        /** @brief `_bUndoDestroy` 면 파괴를 맡습니다(다음 틱 뒤에 꺼 둔다). 병렬 틱에서 불려도 됩니다. */
        [[nodiscard]] bool handleDestroy() const;
        /** @brief 파괴를 맡아 두었으면(꺼 두기 전 요청 포함) true 입니다. */
        [[nodiscard]] bool isDestroyHeld() const;
        /** @brief 맡은 파괴의 되돌림을 쥡니다. 되살리기 직전에 부릅니다(게임 스레드). */
        void holdDestroyUndo( DestroyUndo undo ) const { _undoDestroy = std::move( undo ); }
        /**
         * @brief @p object 가 이번 프레임에 거슬러 읽는 중이라 넘겨받은 것을 스스로 되돌리면 true 입니다(`DestroyUndo` 가 두 번 빼지 않게 묻는다).
         * @param bByProperty 넘겨받은 값이 상태 코덱이 아니라 PROPERTY 에 있으면 true — 그 값은 `_bUndoDestroy` 인 오브젝트만 기록한다.
         */
        [[nodiscard]] static bool isRestoringState( const GameObject& object, bool bByProperty );

    private:
        /** @brief 이번 프레임 몫을 기록하거나 되감습니다(틱 뒤, 게임 스레드). */
        void advance( Duration delta, Duration rewound );
        /** @brief 지금 상태를 프레임 바이트로 뜹니다. 못 뜨면 false 입니다. */
        [[nodiscard]] bool captureFrame( vector<uint8>& outFrame ) const;
        /** @brief 프레임 바이트의 상태를 오브젝트에 되살립니다. */
        void applyFrame( const vector<uint8>& frame );
        /** @brief 컴포넌트마다의 PROPERTY 바이트를 @p outBytes 에 씁니다. 못 쓰는 컴포넌트가 있으면 false 입니다. */
        [[nodiscard]] bool captureProperties( vector<uint8>& outBytes ) const;
        /** @brief `captureProperties` 의 바이트와 지금이 다른 컴포넌트에만 값을 되살립니다. */
        void applyProperties( const uint8* pData, size_t size );
        void clearHistory();
        /** @brief 막힘 규칙이 `Wait` 이고 @p frame 의 자리를 되감기지 않는 물체가 차지하고 있으면 true 입니다. */
        bool isBlocked( const vector<uint8>& frame ) const;
        /** @brief 이 컴포넌트와 시계를 뺀 컴포넌트와 자식 오브젝트를 끕니다(파괴된 것처럼 보이게). */
        void retire();
        /** @brief `retire` 가 끈 것을 다시 켭니다. */
        void revive();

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

        // shortcut: 꺼 둔 오브젝트는 이름 · 핸들로 여전히 찾힌다. 게임 규칙이 세는 대상에 켜면 `isRetired` 를 보게 한다.
        PROPERTY( Category = "Rewind", Tooltip = "Destroying this object keeps it switched off for the history length so rewinding brings it back" )
        uint8 _bUndoDestroy : 1;
        PROPERTY( Category = "Rewind", Tooltip = "Rewinding past the moment this object appeared destroys it (objects spawned during play)" )
        uint8 _bUndoSpawn : 1;
        PROPERTY( RuntimeState, ReadOnly, Watch = "Rewind.Retired", Tooltip = "Destroyed but still rewindable" )
        uint8 _bRetired : 1;
        PROPERTY( Transient )
        uint8 _bRestored : 1; ///< 저장 상태를 읽은 오브젝트다 — 첫 기록이 태어난 때가 아니라 `_bUndoSpawn` 이 지우지 않는다

        PROPERTY( Interface = IDestroyHandler )
        DestroyHandlerPort<RewindComponent> _destroyPort{ *this };
        PROPERTY( Transient )
        mutable atomic<bool> _bDestroyRequested{ false }; ///< 병렬 틱의 `destroy` 가 세워 원자값이다
        PROPERTY( Transient )
        Duration _retiredTime{}; ///< 꺼 둔 뒤 앞으로 흐른 시간
        PROPERTY( Transient )
        vector<uint64> _listRetiredComponent{};
        PROPERTY( Transient )
        vector<uint64> _listRetiredChild{};
        PROPERTY( Transient )
        Duration _spentBudget{};
        PROPERTY( Transient )
        RewindHistory _history{};
        PROPERTY( Transient )
        vector<uint8>      _captureBytes{}; ///< 다음 기록을 담을 버퍼(기록이 밀어낸 프레임의 것을 돌려받아 다시 쓴다)
        GameObjectManager* _pManager{ nullptr };
        PROPERTY( Transient )
        mutable DestroyUndo _undoDestroy{}; ///< 맡은 파괴가 내용을 넘긴 것이면 도로 거두는 일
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
