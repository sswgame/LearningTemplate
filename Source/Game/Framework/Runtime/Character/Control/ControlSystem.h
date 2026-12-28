/**
 * @file ControlSystem.h
 * @brief 씬 하나의 조종자와 폰을 틱 전에 게임 스레드에서 돌려 모든 폰의 이번 틱 의도를 채우는 조종 시스템을 정의합니다.
 * @details 씬 프레임 단계 `FrameSystems` 에서 돈다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"

#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitWriter;
    class ControllerComponent;
    class GameObject;
    class GameObjectHandle;
    class GameObjectManager;
    class IInputCaptureQuery;
    class InputSubsystem;
    class PawnComponent;
    class PlayerControllerComponent;
    class ReplayRecorder;
    struct GameObjectHash;

    /** @brief 폰을 쥔 조종자의 종류입니다(언리얼 `APawn::IsPlayerControlled` · `IsBotControlled`). 감시 값 `*.ControllerType` 가 이름을 읽는다. */
    ENUM()
    enum class PawnControllerType : uint8
    {
        None = 0, ///< 아무도 쥐지 않았다
        Player,   ///< 플레이어 조종자(`PlayerControllerComponent`)
        AI,       ///< AI 조종자(`AIControllerComponent`, 자동 플레이 포함)
        Other,    ///< 그 밖의 조종자(컷신 · 재생 등)
    };

    /**
     * @class ControlSystem
     * @brief 매니저 하나에 하나씩 붙는 조종 시스템입니다. 게임 스레드에서 돕니다.
     * @details `FrameSystems` 단계에서 세 가지를 순서대로 한다.
     *          (1) 자동 빙의를 처리한다. (2) 조종자 없는 폰의 의도를 0 으로 둔다. (3) 조종자마다 의도를 만들어 폰에 넣는다.
     *          조종자와 폰 목록은 씬을 훑지 않고 레지스트리(`ComponentRegistry`)에서 읽는다. 등록 순서대로 돌므로 결정적이다.
     *          의도는 `quantize` 를 거쳐 폰에 넣으므로, 로컬 플레이어도 네트워크나 재생과 같은 값으로 움직인다.
     *          첫 폰이나 조종자가 등록될 때 `getOrCreate` 가 매니저에 붙이고(매니저가 소유), 마지막 것이 빠질 때 `releaseIfUnused` 가 뗀다. 틱만 쓰는 컴포넌트는 `holdTick` · `releaseTick` 으로 쥔다.
     *          GameFramework 모듈이 내려가기 전에 그 컴포넌트가 먼저 지워지므로, 매니저에 이 타입의 객체가 남지 않는다.
     *          에디터가 씬을 멈추면 `GameObjectManager::update` 이 돌지 않으므로 이 단계도 돌지 않는다.
     */
    class SW_GAME_API ControlSystem final : public ISceneMainFrameSystem
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "ControlSystem";

        ControlSystem();
        /** @brief 붙은 리플레이 기록기가 있으면 연결을 끊습니다(`detachReplayRecorder`). */
        ~ControlSystem() override;

        /** @brief @p manager 의 조종 시스템을 반환합니다. 없으면 붙입니다. */
        static ControlSystem& getOrCreate( GameObjectManager& manager );
        /** @brief @p manager 의 조종 시스템을 반환합니다. 없으면 nullptr 이며, 씬을 비우는 중에도 시스템이 먼저 떨어지므로 nullptr 입니다. */
        static ControlSystem* find( const GameObjectManager& manager );
        /**
         * @brief 로컬 플레이어 @p playerIndex 의 조종자를 반환합니다. 없으면 오브젝트 하나를 생성해 만듭니다. 언리얼의 GameMode 가 플레이어마다 PlayerController 를 생성하는 것과 같습니다.
         * @details 오브젝트를 만들기 때문에 게임 스레드의 틱 밖에서 불러야 한다. 자동 빙의나 자동 플레이를 끌 때 플레이어에게 폰을 돌려주는 곳이 쓴다.
         */
        static PlayerControllerComponent* getOrCreatePlayerController( GameObjectManager& manager, uint32 playerIndex );
        /**
         * @brief @p pawn 의 자동 빙의를 지금 합니다(한 번만 — 풀 반환이 되돌린다). 쥔 조종자가 이미 있으면 아무것도 하지 않습니다.
         * @details AI 면 조종자를 세워 폰이 세운 파생으로 적는다(`Component::recordSpawnedChild`, 열쇠 `PawnComponent::kSpawnedControllerKey`).
         *          그래서 조종자 상태는 폰 오브젝트 상태에 실리고, 되살린 폰이 다시 세운 조종자에 다음 시작 단계에서 입혀진다. 게임 스레드의 틱 밖에서 부른다.
         */
        static void autoPossessPawn( GameObjectManager& manager, PawnComponent& pawn );
        /** @brief @p pawn 을 지금 @p controllerObject 위의 조종자가 쥐고 있으면 true 입니다. 디렉터가 자동 플레이 AI 가 폰을 가졌는지 묻는다. */
        static bool isPawnControlledBy( const GameObjectManager& manager, const PawnComponent& pawn, GameObjectHandle controllerObject );
        /** @brief @p pawn 을 지금 쥔 조종자의 종류입니다. */
        [[nodiscard]] static PawnControllerType findControllerType( const GameObjectManager& manager, const PawnComponent& pawn );
        /** @brief 감시 값(`*.ControllerType`)이 읽는 판입니다. 매니저는 폰의 오브젝트에서 얻고, 폰 · 오브젝트 · 매니저가 없으면 값이 없습니다. */
        [[nodiscard]] static optional<PawnControllerType> findControllerType( const PawnComponent* pPawn );
        /**
         * @brief @p pawn 을 이 월드의 로컬 플레이어가 조종하면 true 입니다 — 쥔 조종자가 플레이어 조종자이고 입력 피어가 로컬(0)이다.
         * @details 언리얼 `APawn::IsLocallyControlled`(`APlayerController::IsLocalController`), Godot `is_multiplayer_authority` 자리의 정본 창구다. 클라이언트 월드의 복제 폰 ·
         *          서버의 원격 조종 폰은 거짓이고, 혼자 하는 게임의 플레이어 폰은 참이다. 서버에서 "누구 것인가" 는 `PawnComponent::findInputConnection` 이다.
         */
        static bool isLocallyControlled( const GameObjectManager& manager, const PawnComponent& pawn );
        /**
         * @brief 자동 플레이를 끌 때 폰을 플레이어 0 의 조종자에게 돌려줍니다. 폰이 빈 채이거나 @p autoPlayObject 의 조종자가 쥐었을 때만 옮기며 그때 true 입니다.
         * @details 다른 조종자(컷신 등)가 쥔 폰은 그대로 둔다. 게임 스레드의 틱 밖에서 부른다(조종자를 만들 수 있다). 언리얼 GameMode 의 `SwapPlayerControllers` 자리 —
         *          디렉터 넷이 같은 되돌리기를 저마다 적던 것을 한 곳으로 모았다.
         */
        static bool returnPawnToPlayer( GameObjectManager& manager, PawnComponent& pawn, GameObjectHandle autoPlayObject );
        /** @brief 폰과 조종자가 하나도 등록되어 있지 않고 틱을 쥔 곳(`holdTick`)도 없으면 시스템을 뗍니다. */
        static void releaseIfUnused( GameObjectManager& manager );
        /**
         * @brief 폰 · 조종자가 아닌데 틱이 필요한 컴포넌트(위층의 `InterpToMovementComponent`)가 `onRegister` 에서 부릅니다. 시스템이 없으면 붙입니다.
         * @details 폰 없는 씬에서도 틱의 함수로 움직이는 바닥이 돌아야 한다(언리얼의 월드 시간은 폰과 무관하게 흐른다). 위층 형식을 이 층이 알 수 없어 수로 센다.
         */
        static void holdTick( GameObjectManager& manager );
        /** @brief `holdTick` 의 짝입니다(`onUnregister`). */
        static void releaseTick( GameObjectManager& manager );

        void runMain( GameObjectManager& manager, GameSeconds deltaTime ) override;
        /**
         * @brief 조종자의 판단이 하는 일입니다. 폰의 의도 · 시선 · 빙의를 쓰고(`ControlIntent`), 자동 빙의가 조종자 오브젝트를 만들며(`Structure`),
         *        AI 가 내비게이션 에이전트에 목적지를 건네고 멈추게 합니다(`Navigation`). 폰 자리(AI 의 이동 방향)와 에이전트의 이동 상태는 지난 프레임의 값을 읽습니다.
         *        AI 의 `think` 는 게임이 채우는 훅이라 읽는 것이 더 있을 수 있으나, 쓰기는 이 선언 밖에서 하지 않는 약속입니다.
         */
        SceneFrameAccess getFrameAccess() const override;

        /** @brief 플레이어 조종자가 읽을 입력을 바꿉니다. 테스트와 서버가 씁니다. nullptr 이면 게임 서비스의 입력 관리자를 씁니다. */
        void setInputSubsystem( InputSubsystem* pInput ) { _pInputOverride = pInput; }
        /** @brief 플레이어 조종자가 읽을 입력을 반환합니다. 서버나 헤드리스에서는 없을 수 있습니다. */
        InputSubsystem* findInputManager() const;
        /**
         * @brief @p manager 에서 화면만 움직이는 쪽(카메라 리그 · 뷰 타깃 순환)이 읽을 실제 입력입니다. 리플레이를 트는 동안이나 입력이 없으면 nullptr 입니다.
         * @details 트는 동안에는 호스트의 dt 0 프레임까지 실제 입력을 보지 않는다. 재생 화면은 키가 되살린 카메라 상태와 프리셋이 정하고,
         *          보는 사람의 조작은 재생 자유 시점(`ReplaySubsystem::setFreeCamera`)이 받는다(언리얼 데모 재생의 관전 컨트롤러 자리).
         */
        static InputSubsystem* findLiveInput( const GameObjectManager& manager );
        /**
         * @brief 조종자 없이 자기 액션을 읽는 컴포넌트(폰이 아닌 오브젝트 · 화면 쪽 단축키)가 이 기계에서 @p action 이 이번에 눌렸는지 묻습니다.
         * @details 실제 입력(`findLiveInput`)을 `GameInputView` 로 읽어 리플레이 · UI 가 먹은 입력 · 모달 화면을 거른다. 빈 이름은 false 다.
         */
        [[nodiscard]] static bool wasLiveActionTriggered( const GameObjectManager& manager, const hashed_string& action );
        /** @brief 플레이어 조종자가 볼 입력 포획 질의를 반환합니다. 없을 수 있습니다(테스트 하네스). */
        const IInputCaptureQuery* findInputCapture() const;
        /** @brief 지금까지 돈 틱 수입니다. 기록과 네트워크 창의 틱 번호로 씁니다. */
        uint32 getTick() const { return _tick; }
        /** @brief 틱 번호를 정합니다. 되감기(`ControlSceneRewindTarget`)가 키 스냅샷으로 되돌린 뒤 키를 찍은 틱으로 맞출 때만 씁니다. */
        void setTick( uint32 tick ) { _tick = tick; }

        /**
         * @brief 클라이언트가 예측하는 이 씬의 서버 틱(`NetClock::kTickStep` 단위)을 알립니다 — 예측하는 컴포넌트가 부릅니다. 차이(`서버 틱 − 조종 틱`)만 듭니다.
         * @details 틱 함수 바닥(`InterpToMovementComponent`)이 이 값으로 자리를 낸다. 씬 값 하나라 쓰는 쪽은 바닥을 모르고 바닥은 쓰는 쪽을 모른다 — 예전에는
         *          쓰는 쪽이 씬의 바닥을 모두 돌며 칸마다 써 넣었다(틱 안 씬 순회, 바닥 틱과 겹치는 쓰기). 병렬 틱에서 쓰므로 원자값이고, 같은 프레임에 바닥이
         *          이 값을 읽게 하는 순서는 `setServerTickSource` 의 선행 조건이 맡는다. 값은 `예측하는 입력 틱 + 서버 차이` 다 — 서버의 바닥은 월드의 서버 시계(`SceneNetContextSubsystem`)를 바로 본다.
         */
        void publishServerTick( int64 serverTick ) { _serverTickOffset.store( serverTick - static_cast<int64>( _tick ), std::memory_order_release ); }
        /** @brief 지금 조종 틱에 맞춘 서버 틱입니다. 아무도 알리지 않았으면 조종 틱과 같습니다(차이 0). 0 아래로 내려가지 않습니다. */
        uint32 getServerTick() const
        {
            const int64 serverTick = static_cast<int64>( _tick ) + _serverTickOffset.load( std::memory_order_acquire );
            return serverTick > 0 ? static_cast<uint32>( serverTick ) : 0u;
        }
        /**
         * @brief 서버 틱을 알리는 틱(`publishServerTick` 을 부르는 컴포넌트의 주 틱)입니다. 서버 틱을 읽는 서브틱이 이것을 선행 조건으로 걸어 같은 프레임의 값을 읽는다.
         * @details 시작 · 끝(게임 스레드, 틱 밖)에서만 바꾼다 — 읽는 틱과 겹치지 않는다. 언리얼 `AddTickPrerequisiteComponent` 의 대상을 씬이 하나 알려 주는 자리다.
         */
        void                 setServerTickSource( const SubTickHandle& source ) { _serverTickSource = source; }
        const SubTickHandle& getServerTickSource() const { return _serverTickSource; }

        /**
         * @brief 로컬 플레이어가 지금 보는 시각을 알립니다 — 복제된 월드를 보간해 그리는 쪽(복제 클라이언트)이 프레임마다 그린 값을 부릅니다. 다음 프레임의 입력이 이 화면을 보고 낸 것이다.
         * @details 아무도 알리지 않으면 지금(`makePresent`)이다. 게임 스레드의 틱 밖(틱 뒤 작업)에서만 부른다.
         */
        void                   publishViewTick( ControlViewTick viewTick ) { _viewTick = viewTick; }
        const ControlViewTick& getViewTick() const { return _viewTick; }

        /**
         * @brief 의도 기록을 켜거나 끕니다. 켤 때 기록을 비우고 폰마다 @p capacityTicks 틱 크기의 고리를 잡습니다.
         * @details 켠 뒤에는 틱마다 모든 폰의 의도(폰에 넣은 값)를 적는다.
         *          끄면 기록은 남으며, `getHistory` 를 `ReplayRecorder::appendIntentHistory` 에 넘겨 `.swreplay` 로 쓸 수 있다.
         */
        void                        setRecording( bool bRecording, int32 capacityTicks = ControlIntentHistory::kDefaultCapacityTicks );
        bool                        isRecording() const { return _bRecording == SW_TRUE; }
        const ControlIntentHistory& getHistory() const { return _history; }
        /**
         * @brief 틱마다 이 시스템이 부를 리플레이 기록기를 붙입니다. 붙이면 의도 기록을 켠다(기록기는 의도를 이 기록에서 읽는다).
         * @details 시뮬레이션이 돈 틱(dt > 0)마다 틱 첫머리의 상태 해시와 그 틱의 의도 · dt 를 기록기에 넣는다. 언리얼 `UDemoNetDriver` 가 틱마다 스트리머에 덩이를 넘기는 자리다.
         *          연결은 두 쪽 수명에 묶인다. 이 시스템이 사라지면(장면을 내림 · 마지막 폰이 빠짐 · 키 복원) 소멸자가 끊고(`ReplayRecorder::isAttached` 가 거짓),
         *          기록기가 먼저 사라지면 기록기의 소멸자가 끊는다. 어느 쪽에도 사라진 주소가 남지 않는다. 앞에 붙은 다른 기록기는 떼어진다.
         * @return 이 시스템이 기록기가 받을 틱(`ReplayRecorder::getAttachTick`, 처음은 첫 키 틱 · 뗀 뒤는 뗀 틱)에 서 있지 않거나 기록기가 이미 다른 시스템에 붙어 있으면
         *         오류를 남기고 붙이지 않는다. 첫 키와 첫 dt 가 같은 틱이어야 재생이 첫 키에서 시작하고, 다시 붙을 때 그 틱이어야 dt 가 빈틈 없이 이어진다.
         */
        [[nodiscard]] bool attachReplayRecorder( ReplayRecorder& recorder );
        /** @brief 붙은 기록기를 뗍니다. 기록기는 지금 틱을 다시 받을 틱으로 적는다. 없으면 할 일이 없습니다. */
        void detachReplayRecorder();
        /**
         * @brief 시뮬레이션이 도는 틱(dt > 0)마다 틱 첫머리의 상태 해시를 잴지 정합니다. 리플레이 기록기가 붙어 있으면 이 값과 상관없이 잰다.
         * @details 리플레이의 상태 해시는 기록과 재생 모두 이 자리 하나에서 잰다. 리플레이 쪽에서 장면 해시(`SceneIterationKey`)를 받는 것은 이 시스템뿐이다.
         *          재생 세계(`ControlSceneRewindTarget::stepReplayTick`)가 틱마다 켜고 틱 뒤에 `getTickStateHash` 를 읽는다. 꺼 두면 해시 비용이 없다.
         */
        void setStateHashMeasured( bool bMeasured ) { _bMeasureStateHash = bMeasured ? SW_TRUE : SW_FALSE; }
        /** @brief 마지막으로 잰 틱의 첫머리 상태 해시입니다. 잰 적이 없으면 0 입니다. */
        uint64 getTickStateHash() const { return _tickStateHash; }
        /** @brief `getTickStateHash` 를 잰 자리의 오브젝트별 해시입니다(접으면 그 값). 재생이 갈린 틱에서 기록 요약과 견준다. 잰 적이 없으면 빈 목록입니다. */
        const vector<GameObjectHash>& getTickObjectHashes() const { return _tickObjects; }
        /**
         * @brief @p manager 의 상태 해시를 오브젝트마다 나눈 목록입니다(`GameObjectHash::collectObjects`, 접으면 `getTickStateHash` 와 같은 값).
         * @details 두 리플레이가 갈라진 틱에서 어느 오브젝트가 다른지 짚는 데 쓴다(`replay.diff`). 씬 순회 열쇠를 이 시스템만 받으므로 여기 둔다.
         */
        static void collectStateObjects( const GameObjectManager& manager, vector<GameObjectHash>& outObjects );
        /** @brief @p manager 의 지금 상태 해시입니다(틱 첫머리에 재면 `getTickStateHash` 와 같은 값). 로컬 킬캠이 죽은 자리와 복귀한 자리를 견줄 때 틱 밖에서 잰다. */
        static uint64 computeStateHash( const GameObjectManager& manager );
        /**
         * @brief 다음 틱 첫머리에 @p controller 가 @p pawn 을 쥐게 합니다. @p pawn 이 무효면 놓게 합니다.
         * @details 조종자가 의도를 내는 중(`produceIntent`)에 빙의를 옮길 때 쓴다.
         *          요청 즉시 옮기면 등록 순서에 따라 같은 틱에 두 조종자가 같은 폰을 몰거나 아무도 몰지 않게 된다.
         */
        void queuePossess( const TComponentHandle<ControllerComponent>& controller, const TComponentHandle<PawnComponent>& pawn );
        /**
         * @brief @p pawn 을 새로 쥐거나 이어 쥘 때, 아직 적용하지 않은 옛 넘기기를 버립니다 — @p pawn 에 걸린 것과 @p releasingController 가 놓기로 한 것.
         * @details 남기면 다음 틱 첫머리의 옛 요청이 새 조종을 곧바로 뺏는다(기록 트랙이 끝난 틱 뒤에 새 트랙을 거는 경우).
         */
        void cancelQueuedPossess( const TComponentHandle<ControllerComponent>& releasingController, const TComponentHandle<PawnComponent>& pawn );

        /**
         * @brief 폰 없이 디렉터 명령으로 조작하는 판의 입력(`GameModeInput` 이 읽은 답) 한 틱을 디렉터 입력 트랙(`ControlIntentTrackType::GameModeInput`) @p trackName 에 넣습니다. 기록 중이 아니면 할 일이 없습니다.
         * @details 폰 의도와 같은 기록 · 같은 `Intent` 덩이에 실려(`ReplayRecorder::recordIntents`) 재생이 같은 틱에 같은 답을 낸다. 락스텝 게임이 명령 큐를 틱에 묶어 싣는 자리다.
         */
        void recordGameModeInput( const hashed_string& trackName, const ControlIntent& intent );
        /** @brief 재생 세계가 틱을 도는 동안 디렉터 입력을 낼 기록입니다. nullptr 이면 실제 입력을 읽습니다(`ControlSceneRewindTarget::advanceScene` 이 틱 앞뒤로 걸고 푼다). */
        void setPlaybackHistory( const ControlIntentHistory* pHistory ) { _pPlaybackHistory = pHistory; }
        bool isPlayingBack() const { return _pPlaybackHistory != nullptr; }
        /** @brief 재생 중인 기록에서 디렉터 입력 트랙 @p trackName 의 지금 틱 답입니다. 그 틱에 기록이 없거나 재생 중이 아니면 nullptr 입니다. */
        const ControlIntent* findPlaybackIntent( const hashed_string& trackName ) const;

        /**
         * @brief 화면 · 개발 명령이 게임 상태를 바꾸기 전에 지나는 입구입니다. 허락하면 @p apply 를 증표(`AcceptedGameCommand`)와 함께 부르고 true 입니다.
         * @details 리플레이를 트는 중이면 false 이고 @p apply 를 부르지 않는다(재생 중 UI 는 읽기 전용). 기록 중이면 @p target 의 이름과 명령 바이트 @p command 를 다음 틱의
         *          명령 트랙(`ControlIntentTrackType::Command`)에 쌓는다. 재생은 그 틱 앞에 @p target 이름의 오브젝트가 내보내는 `ICommandable` 로 같은 바이트를 넘긴다(`replayCommands`).
         *          가방의 쓰기 API 는 증표를 받으므로 새 화면이 이 입구를 빠뜨리면 컴파일되지 않는다. 한 틱의 명령이 `ControlIntent::kMaxCommandBytes` 를 넘으면 거절한다.
         */
        template <typename TApply>
        static bool acceptCommand( GameObject& target, const BitWriter& command, TApply&& apply )
        {
            if ( recordCommand( target, command ) == false )
                return false;
            apply( AcceptedGameCommand{} );
            return true;
        }
        /** @brief 명령 트랙의 한 틱 바이트 @p bytes 를 @p firstByte 부터 차례로 받는 쪽에 넘깁니다(재생 세계가 틱 앞에 부른다). 받는 쪽이 없으면 알리고 건너뜁니다. */
        static void replayCommands( GameObjectManager& manager, const vector<uint8>& bytes, size_t firstByte );
        /** @brief 다음 틱에 실릴 명령 바이트 수입니다. 키를 찍을 때 이만큼은 이미 상태에 들어 있다(재생 세계가 키에 적어 그 키로 되돌린 뒤 건너뛴다). */
        uint32 getPendingCommandByteCount() const { return static_cast<uint32>( _pendingCommandBytes.size() ); }

    private:
        /** @brief `acceptCommand` 의 허락 · 기록입니다. 재생 중이거나 이 틱의 명령 바이트가 찼으면 false 입니다. */
        [[nodiscard]] static bool recordCommand( GameObject& target, const BitWriter& command );
        /** @struct QueuedPossess @brief 다음 틱 첫머리로 미룬 빙의 하나입니다. */
        struct QueuedPossess
        {
            TComponentHandle<ControllerComponent> _controller{};
            TComponentHandle<PawnComponent>       _pawn{}; ///< 무효면 놓는다
        };
        /** @brief 자동 빙의가 설정됐지만 빙의한 조종자가 없는 폰을 플레이어 0 이나 AI 조종자에게 빙의시킵니다. */
        void autoPossess( GameObjectManager& manager );
        /** @brief `queuePossess` 로 미룬 빙의를 넣은 순서대로 처리합니다. */
        void applyQueuedPossess( GameObjectManager& manager );
        /** @brief 빠른 시계만 도는 추가 걸음이면 그 걸음에 드는 폰의 발동 사건을 지웁니다(첫 걸음이 이미 봤다). */
        static void clearRepeatedTriggers( GameObjectManager& manager );
        /** @brief 틱마다 모든 폰의 의도를 기록에 넣습니다. */
        void recordIntents( GameObjectManager& manager );

    private:
        ControlIntentHistory                    _history;
        vector<TComponentHandle<PawnComponent>> _autoPossessPawns; ///< 이번 프레임에 자동 빙의할 폰(레지스트리를 도는 동안 오브젝트를 만들지 않게 모은다)
        vector<QueuedPossess>                   _queuedPossesses;
        InputSubsystem*                         _pInputOverride;
        ReplayRecorder*                         _pReplayRecorder;     ///< 틱마다 부를 기록기(`attachReplayRecorder`, 빌린 것)
        const ControlIntentHistory*             _pPlaybackHistory;    ///< 디렉터 입력을 낼 재생 기록(`setPlaybackHistory`, 빌린 것)
        SubTickHandle                           _serverTickSource;    ///< 서버 틱을 알리는 틱(없으면 빈 핸들)
        atomic<int64>                           _serverTickOffset;    ///< 서버 틱 − 조종 틱(`publishServerTick`)
        ControlViewTick                         _viewTick;            ///< 로컬 플레이어가 보는 시각(`publishViewTick`)
        vector<GameObjectHash>                  _tickObjects;         ///< 마지막으로 잰 틱 첫머리의 오브젝트별 해시(`getTickObjectHashes`)
        vector<uint8>                           _pendingCommandBytes; ///< 다음 틱에 실을 명령(`acceptCommand`, [이름][명령] 블롭 쌍)
        uint64                                  _tickStateHash;       ///< 마지막으로 잰 틱 첫머리의 상태 해시(`getTickStateHash`)
        uint32                                  _tick;
        uint32                                  _tickHolderCount; ///< 폰 · 조종자 없이 틱만 쓰는 컴포넌트 수(`holdTick`)
        uint8                                   _bRecording        : 1;
        uint8                                   _bMeasureStateHash : 1;
        uint8                                   _bCommandTrackOpen : 1; ///< 이 기록에 명령 트랙이 열렸다(그 뒤로 틱마다 이어 실어 트랙이 끊기지 않게 한다)
        [[maybe_unused]] uint8                  _reserved          : 5;
    };
} // namespace sw
