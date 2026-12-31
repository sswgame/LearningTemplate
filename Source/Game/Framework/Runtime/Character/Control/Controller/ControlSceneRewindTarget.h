/**
 * @file ControlSceneRewindTarget.h
 * @brief 되감기 세션(`IntentRewindSession`)이 다루는 장면 하나입니다 — 게임 인스턴스의 스냅샷으로 키를 찍고 되돌리고, 기록된 의도를 키 틱부터 다시 틉니다.
 * @details - 키: `IGameStateHost::captureSnapshot( Snapshot )` 의 바이트 뒤에 시뮬레이션 상태 덩이(`SubsystemSimulationChunks`)를 붙인 것. 덩이는 씬 서브시스템
 *            (형식의 `kSimulationState` 가 `SubsystemSimulationState::snapshotted` 인 물리 · 내비게이션 · 애니메이션 · 힘장)과 엔진 · 게임 인스턴스 범위 서브시스템이 싣는다.
 *            이벤트 큐는 형식이 지워진 값이라 싣지 못한다. 틱마다 · 키를 찍기 전에 비우고, 되돌릴 때는 버린다.
 *            되돌리면 장면의 오브젝트가 모두 다시 만들어지고, 조종 시스템도 장면과 함께 떨어졌다 다시 붙으므로 틱 번호(`ControlSystem::setTick`)를 키 틱으로 맞춘다.
 *          - 의도: 되돌린 뒤 기록(`ControlIntentHistory`)의 트랙을 키 틱부터 다시 싣는다(`IntentPlayback::resumeAt`). 키 뒤에 처음 선 폰의 트랙은
 *            틱을 돌 때마다 그 첫 틱 앞에서 건다(`IntentPlayback::startTracksBeginningAt`). 재생의 틱 번호는 재생을 시작한 틱을 0 으로
 *            센 값이라, 기록은 그 장면을 처음부터 같은 고정 프레임으로 돌릴 때만 같은 궤적이다(`ControlIntentHistory`).
 *            기록은 이 세계가 값으로 들고 재생기가 파일을 열 때 채운다(`loadRecording`). 라이브 조종 시스템의 기록을 빌리면 키 복원이 그 시스템을 떼어 내 참조가 죽는다.
 *          - 한 틱: 장면의 `update` 를 고정 프레임 시간으로 한 번 부른다. 장면 하나를 이 세계가 돌리는 동안 호스트는 같은 장면을 돌리지 않는다(되감는 프레임의 화면은 멈춘 그림).
 *          리플레이 씬(플레이 씬을 건드리지 않고 스냅샷으로 띄운 별도 장면)은 그 장면의 관리자와 게임 인스턴스를 넘기면 같은 길로 돈다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"

namespace sw
{
    class GameObjectManager;
    class IGameStateHost;

    /**
     * @class ControlSceneRewindTarget
     * @brief 장면 하나를 `IIntentRewindTarget` 로 보이게 하는 짝입니다. 넘긴 참조들은 이 객체보다 오래 살아야 합니다.
     */
    class SW_GAME_API ControlSceneRewindTarget final : public IIntentRewindTarget
    {
    public:
        /**
         * @param instance 스냅샷을 찍고 되돌릴 게임 인스턴스(활성 장면이 @p manager 의 것이어야 한다)
         * @param manager 돌릴 장면의 오브젝트 관리자
         * @param fixedDeltaSeconds 한 틱의 시간(초). 기록과 같은 값이어야 한다
         */
        ControlSceneRewindTarget( IGameStateHost& instance, GameObjectManager& manager, float32 fixedDeltaSeconds );

        uint32 getTick() const override;
        /** @brief @p file 의 `Intent` 덩이를 이 세계의 의도 기록으로 읽습니다. 되돌린 뒤 이 기록의 트랙이 키 틱부터 다시 선다. 깨진 덩이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadRecording( const ReplayFile& file ) override;
        [[nodiscard]] bool captureKey( vector<uint8>& outBytes ) override;
        [[nodiscard]] bool restoreKey( uint32 keyTick, const vector<uint8>& bytes ) override;
        void               stepTick() override;
        /** @brief 장면의 `update` 를 @p deltaSeconds 로 한 번 부르고, 그 틱의 조종 단계 첫머리에서 잰 해시(`ControlSystem::getTickStateHash`)를 돌려줍니다. */
        [[nodiscard]] uint64 stepReplayTick( float32 deltaSeconds ) override;
        /** @brief 조종 시스템이 같은 자리에서 모은 오브젝트별 해시(`ControlSystem::getTickObjectHashes`)입니다. 조종 시스템이 없으면 nullptr 입니다. */
        const vector<GameObjectHash>* findTickObjectHashes() const override;

    private:
        /** @brief 장면 한 프레임을 @p deltaTime 으로 돕니다. 이 매니저를 가진 활성 씬이 있으면 `Scene::update`, 없으면(테스트 세계) 매니저만 돈다. */
        void advanceScene( GameSeconds deltaTime );

    private:
        IGameStateHost&      _instance;
        GameObjectManager&   _manager;
        ControlIntentHistory _history; ///< 다시 틀 의도(`loadRecording`). 비어 있으면 되돌린 뒤 폰을 몰지 않는다
        float32              _fixedDeltaSeconds;
        uint32               _keyTick;              ///< 마지막으로 되돌린 키 틱
        uint32               _appliedCommandBytes;  ///< 그 키가 이미 담은 그 틱의 명령 바이트 수(그 틱을 돌면 0 으로 돌아간다)
        Subscription         _syncStepSubscription; ///< 기록 · 재생하는 동안 물리 스텝을 미루지 않는다 — 키가 틱 끝의 물리 상태를 들고, 기록과 재생의 그림 · 이벤트 자리가 같아야 한다
    };
} // namespace sw
