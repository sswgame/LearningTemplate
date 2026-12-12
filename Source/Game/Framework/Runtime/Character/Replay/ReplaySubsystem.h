/**
 * @file ReplaySubsystem.h
 * @brief 리플레이 기록 · 재생 세션입니다(재생은 `startPlayback`). 활성 장면 하나를 세계(`ControlSceneRewindWorld`)로 세우고 기록기(`ReplayRecorder`)를 쥐어 조종 시스템에 붙이며, 프레임 앞 키 찍기 · 씨앗 · 도착 · 저장을 맡습니다.
 * @details 언리얼 `UReplaySubsystem`(게임 인스턴스 서브시스템, `RecordReplay` · `StopReplay`) 자리다. 패킷을 받는 `UDemoNetDriver` 몫은 조종 시스템이 틱 안에서 넣는 의도 · dt · 해시다.
 *          - 프레임 앞: 게임 인스턴스의 `update` 끝(씬 틱 바로 앞, 같은 게임 dt)에서 `captureKeyIfDue` 를 부르고, 지난 프레임에 오른 스트리밍 조각을 도착으로 적는다.
 *            도착은 다음에 돌 틱에 적힌다. 재생도 같은 자리에서 그 틱의 도착을 내놓으면 같은 틱에 드러난다.
 *          - 씨앗: 이 세션이 든 받는 칸(`WorldSeedSink`)을 게임 인스턴스가 게임 범위에 드러내고, `WorldSeed::makeForWorld` 의 서버 갈래가 그 칸을 부른다.
 *            바닥(난수)은 이 형식을 모른다. 기록 중이 아니면 할 일이 없다.
 *          - 기록기와 조종 시스템의 연결은 두 쪽 수명에 묶인다(`ReplayRecorder::isAttached`). 장면이 내려가 조종 시스템이 사라지면 연결이 끊기고 다음 프레임에 기록을 멈춘다.
 *            장면이 살아 있는 채 활성 장면만 바뀌어도 멈춘다(리플레이 하나는 장면 하나다). 어느 쪽이든 사라진 장면은 만지지 않는다.
 *          게임 스레드에서만 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Replay/ReplayFile.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class GameSceneSubsystem;
    class IGameStateHost;
    class ReplayPlayer;

    /** @brief 마지막 재생이 멈춘 까닭입니다(`ReplaySubsystem::getLastPlaybackEnd`). 시나리오 `<ExpectReplayFinished>` 가 판정에 쓴다. */
    enum class ReplayPlaybackEnd : uint8
    {
        None,         ///< 멈춘 재생이 없다(틀고 있거나 튼 적이 없다)
        Finished,     ///< 끝 틱까지 기록과 같았다
        Diverged,     ///< 상태 해시가 기록과 갈라졌다(`Replay.Diverged`)
        SceneChanged, ///< 활성 장면이 바뀌었다
        Stopped,      ///< 부른 쪽이 멈췄다(`stopPlayback` · 새 재생 · 종료)
    };

    /**
     * @class ReplaySubsystem
     * @brief 게임 인스턴스 하나의 리플레이 기록 세션입니다(`game::findSubsystem<ReplaySubsystem>()`).
     * @details 반사는 개발 도구가 감시 값을 이름으로 찾게 하려는 것이다(`FUNCTION( Watch )`, `ReflectedDevEntrySubsystem`) — 형식 이름이 `kSubsystemName` 과 같아야 한다.
     */
    REFLECT()
    class SW_GAME_API ReplaySubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 리플레이 기록 도구
        static constexpr const utf8*              kSubsystemName   = "ReplaySubsystem";

        /**
         * @param instance 키 스냅샷을 찍을 게임 인스턴스(이 서브시스템을 소유한다)
         * @param sceneFlow 같은 인스턴스의 씬 흐름(맡긴 씬 이동이 있으면 명령줄 리플레이를 미룬다)
         */
        ReplaySubsystem( IGameStateHost& instance, const GameSceneSubsystem& sceneFlow );
        ~ReplaySubsystem() override;

        ReplaySubsystem( const ReplaySubsystem& )            = delete;
        ReplaySubsystem& operator=( const ReplaySubsystem& ) = delete;

        const utf8* getSubsystemName() const override { return kSubsystemName; }
        /** @brief 명령줄로 건 기록(`-replayRecord`)이면 그 파일에 쓴 뒤 기록과 재생을 멈춥니다. */
        void shutdownSubsystem() override;

        /**
         * @brief 활성 장면의 기록을 시작합니다. 첫 키를 지금 틱에서 찍고 조종 시스템에 기록기를 붙입니다.
         * @param keyIntervalTicks 탐색용 키 간격(틱). 0 이면 거절한다
         * @return 이미 기록 중이거나, 활성 장면이 없거나, 빌드 id 가 없거나, 첫 키를 찍지 못하거나, 조종 시스템이 붙이기를 거절하면 실패입니다(아무것도 바꾸지 않는다).
         */
        [[nodiscard]] expected<void> startRecording( uint32 keyIntervalTicks );
        /** @brief 기록을 멈추고 버립니다. 기록 중이 아니면 할 일이 없습니다. */
        void stopRecording();
        /**
         * @brief 기록을 멈추고 기록한 파일을 돌려줍니다. 기록 중이 아니었으면 실패입니다.
         * @details 디스크에 두는 일은 부른 쪽 몫이다(`ReplayFile::write`). 언리얼 `UDemoNetDriver` 가 그릇을 `INetworkReplayStreamer` 에 맡기는 것과 같은 갈림이다.
         *          시나리오 단계 `ReplayStopRecording` 은 경로 파일로 쓰고, 플레이어가 남기는 리플레이는 `ILocalStore` 슬롯(`LocalStoreSubsystem::submitWrite`)으로 둔다.
         */
        [[nodiscard]] expected<ReplayFile> finishRecording();
        FUNCTION( Watch = "Replay.Recording", Tooltip = "1 while a replay is being recorded (also during a killcam), else 0" )
        bool isRecording() const { return _pRecording != nullptr; }
        /** @brief 기록을 시작한 틱입니다. 기록 중이 아니면 0 입니다. */
        uint32 getRecordingStartTick() const;
        /** @brief 지금까지 기록한 덩이 수입니다. 기록 중이 아니면 0 입니다. */
        size_t getRecordedChunkCount() const;
        /** @brief 기록을 시작한 뒤 돈 조종 틱 수입니다. 기록 중이 아니면 0 입니다. */
        FUNCTION( Watch = "Replay.RecordedTicks", Tooltip = "Control ticks recorded since the replay recording started (0 when not recording)" )
        uint32 getRecordedTickCount() const;

        /**
         * @brief @p file 을 활성 장면에 틉니다(언리얼 `UReplaySubsystem::PlayReplay` 자리). 기록을 시작한 틱의 키로 되돌린 뒤 프레임마다 기록 틱 하나를 기록 dt 로 돈다.
         * @details 트는 동안 게임 시간 정지(`GamePauseReason::Host`)를 쥐어 호스트의 씬 틱은 dt 0 으로 지나가고(조종 틱이 오르지 않는다) 장면은 이 세션이 돌린다.
         *          끝에 닿거나 해시가 갈라지거나(`Replay.Diverged`) 활성 장면이 바뀌면 멈추고 정지를 푼다. 장면은 멈춘 자리의 상태로 남는다. 앞에 틀던 것은 먼저 멈춘다.
         * @return 기록 중이거나, 활성 장면 · 게임 시간 서비스가 없거나, 재생기가 파일을 열지 못하면 실패입니다.
         */
        [[nodiscard]] expected<void> startPlayback( ReplayFile file );
        /** @brief 트는 기록의 틱 @p tick 으로 탐색합니다(`ReplayPlayer::seek`). 프레임마다 정한 틱 수만큼 나눠 돈다. 틀고 있지 않거나 탐색하지 못하면 실패입니다. */
        [[nodiscard]] expected<void> seekPlayback( uint32 tick );
        /**
         * @brief 배속입니다. 렌더 프레임 하나에 돌 기록 틱 수이고 0 이면 일시정지다(`ReplayPlayer::setTicksPerFrame`). 시간 배율은 쓰지 않는다(고정 틱이 그대로여야 같은 궤적이다).
         * @return 틀고 있지 않으면 실패입니다.
         */
        [[nodiscard]] expected<void> setPlaybackTicksPerFrame( uint32 ticksPerFrame );
        /**
         * @brief 자유 시점을 켜거나 끕니다. 켜면 지금 화면 카메라의 자리 · 시선 · 시야각에서 재생 카메라를 세우고 컷 자리를 쥔다(언리얼 리플레이 관전자의 자유 카메라).
         * @details 재생 카메라는 파생 오브젝트(`GameObject::setTransient`)라 상태 해시 · 키 스냅샷이 건너뛴다. 기록과 견주는 상태에 끼면 재생이 거짓으로 갈라진다.
         *          키 복원(탐색)이 장면을 다시 지어 카메라가 사라지면 다음 프레임에 같은 자리로 다시 세운다.
         *          켠 동안 포토 모드 조작 맵(`PhotoModeControls`)으로 움직이고(실제 경과 시간, 게임 입력 레이어는 막는다), 키 · 패드 조작이 포토 모드와 같다.
         * @return 틀고 있지 않거나, 켤 때 시작할 화면 카메라가 없거나, 조작 맵을 읽지 못하거나, 재생 카메라를 세우지 못하면 실패입니다.
         */
        [[nodiscard]] expected<void> setFreeCamera( bool bFreeCamera );
        /** @brief 재생 카메라를 씬 자리 @p position · 회전(라디안, 피치 · 요 · 롤) @p rotation 으로 옮깁니다. 자유 시점이 꺼져 있으면 실패입니다. */
        [[nodiscard]] expected<void> setFreeCameraPose( const float3& position, const float3& rotation );
        FUNCTION( Watch = "Replay.FreeCamera", Tooltip = "1 while the playing replay looks through its free camera, else 0" )
        bool isFreeCamera() const;
        /** @brief 재생을 멈추고 게임 시간 정지를 풉니다. 킬캠이었으면 죽은 자리로 돌아가 기록을 잇는다(`startKillcam`). 틀고 있지 않으면 할 일이 없습니다. */
        void stopPlayback();
        FUNCTION( Watch = "Replay.Playing", Tooltip = "1 while a replay or a killcam plays, else 0" )
        bool isPlaying() const { return _pPlayback != nullptr; }
        /** @brief 트는 기록을 탐색하는 중이면 true 입니다(`ReplayPlayer::isSeeking`). 틀고 있지 않으면 false 입니다. */
        FUNCTION( Watch = "Replay.Seeking", Tooltip = "1 while the playing replay seeks to a tick" )
        bool isSeeking() const;
        /**
         * @brief 게임 범위의 리플레이 세션이 트는 중이면 true 입니다(언리얼 `UWorld::IsPlayingReplay` 자리). 세션이 없으면 false 다.
         * @details 트는 동안 UI 는 읽기 전용이다. 게임 상태를 바꾸는 화면 명령(인벤토리 · 상점)은 이 값을 보고 내지 않는다. 그 명령은 기록에 실리지 않아 재생이 기록과 갈린다.
         */
        static bool isPlayingInGame();
        /** @brief 트는 재생기입니다. 틀고 있지 않으면 nullptr 입니다. */
        const ReplayPlayer* findPlayer() const;
        /** @brief 트는 기록의 시작 틱부터 센 지금 틱입니다(`replay.seek 0s` 뒤 0). 틀고 있지 않으면 값이 없다. */
        FUNCTION( Watch = "Replay.PlaybackTick", Tooltip = "Tick of the playing replay counted from its recording start (no value when nothing plays)" )
        optional<uint32> findPlaybackTick() const;
        /** @brief 마지막 재생이 멈춘 까닭입니다. 새 재생을 시작하면 `None` 으로 돌아간다. */
        ReplayPlaybackEnd getLastPlaybackEnd() const { return _lastPlaybackEnd; }
        /** @brief 마지막 재생이 갈라졌으면 기록과 다른 오브젝트 글(`ReplayPlayer::getDivergedObjects`)입니다. 시나리오 `<ExpectReplayFinished>` 가 실패 글에 싣는다. 아니면 빈 글입니다. */
        const string& getLastDivergedObjects() const { return _lastDivergedObjects; }

        /**
         * @brief 로컬 킬캠입니다. 지금 기록의 마지막 @p length(기록 시간)를 다시 튼 뒤 이 자리로 돌아와 기록을 잇는다(언리얼 리플레이 킬캠의 로컬 판).
         * @details 지금 틱(죽은 자리)의 키를 찍어 `Restore` 로 표시하고(`ReplayRecorder::captureRestorePoint`) 기록기를 뗀 뒤, 기록 사본을 재생으로 열어
         *          `ReplayPlayer::findTickBeforeEnd` 로 탐색한다. 트는 동안은 재생과 같다(게임 시간 정지 · 배속 · 자유 시점 · 갈라지면 멈춤). 끝나거나 멈추면(`stopPlayback`)
         *          죽은 자리 키로 되돌리고 상태 해시를 죽은 자리와 견준 뒤(다르면 `ReplaySubsystem.KillcamStateDiffers`) 기록기를 다시 붙인다(`ReplaySubsystem.KillcamReturned`).
         *          넷 판 킬캠(샷캠 연출, `KillcamComponent`)과는 따로다.
         * @return 기록 중이 아니거나, 이미 킬캠 중이거나, 장면이 사라졌거나, 키를 찍지 못하면 실패이고 아무것도 바꾸지 않는다. 재생을 열거나 탐색하지 못하면 죽은 자리로 돌아와 실패를 돌려준다.
         */
        [[nodiscard]] expected<void> startKillcam( Duration length );
        /** @brief 킬캠을 트는 중이면 true 입니다. 기록 중의 재생은 킬캠뿐이다. */
        bool isKillcam() const { return _pRecording != nullptr && _pPlayback != nullptr; }

        /**
         * @brief 디스크의 `.swreplay` 를 이 빌드의 리플레이로 읽습니다(빌드 id 대조, `ReplayFile::read`). 재생 막대의 불러오기와 개발 명령 `replay.diff` 가 쓴다.
         * @return 파일을 못 읽었거나, 이 빌드에 빌드 id 가 없거나, 파일이 거절되면(까닭은 로그) 실패입니다.
         */
        [[nodiscard]] static expected<ReplayFile> readFile( const AbsolutePath& path );

        /** @brief 서버 씨앗을 받는 칸입니다. 게임 범위에 `WorldSeedSink` 로 드러낸다(`GameInstance` 생성자). 받은 씨앗은 지금 틱에 적는다. */
        WorldSeedSink& getWorldSeedSink() { return _seedSink; }
        /**
         * @brief 프레임 하나를 돌기 전에 부릅니다(`GameInstance::update` 끝). @p deltaTime 은 이번 프레임에 장면이 받을 게임 dt 다.
         * @details 첫 씬이 서면 명령줄 요청(`ReplayLaunchSubsystem`)을 한 번 건다. 기록 중이 아니면 그 밖에 할 일이 없다. 조종 시스템이 기록기를 놓았거나 활성 장면이 바뀌었으면 기록을 멈춘다.
         */
        void update( GameSeconds deltaTime );

    private:
        /** @brief 기록 하나(세계 · 기록기 · 스트리밍 번호). 기록기가 세계 주소를 빌리므로 힙에 둔다(정의는 .cpp). */
        struct Recording;
        /** @brief 재생 하나(파일 · 세계 · 재생기 · 시간 정지). 재생기가 파일과 세계 주소를 빌리므로 힙에 둔다(정의는 .cpp). */
        struct Playback;

        /** @brief 서버가 뽑은 씨앗을 지금 틱에 적습니다(`_seedSink` 가 부른다). 기록 중이 아니면 할 일이 없습니다. */
        void recordSeed( uint32 seed );
        /** @brief @p file 을 @p manager 에 재생으로 열고 게임 시간 정지를 쥡니다(`startPlayback` · `startKillcam`). */
        [[nodiscard]] expected<void> openPlayback( GameObjectManager& manager, ReplayFile file );
        /** @brief 킬캠 재생을 닫은 뒤 부릅니다. 죽은 자리 키로 되돌려 해시를 견주고 기록기를 다시 붙입니다. 장면이 바뀌었거나 되돌리지 못하면 기록을 멈춥니다. */
        void returnFromKillcam();
        /** @brief 재생 프레임 하나입니다. 끝 · 갈라짐 · 장면 바뀜이면 재생을 멈춥니다. */
        void updatePlayback();
        /** @brief 틀고 있으면 멈추고 그 까닭을 @p end 로 남깁니다. */
        void endPlayback( ReplayPlaybackEnd end );
        /**
         * @brief 첫 씬이 서고 맡긴 씬 이동이 없으면 명령줄 요청을 겁니다(기록 시작 또는 파일을 읽어 재생). 아직이면 다음 프레임에 다시 본다.
         * @details 요청을 지키지 못하면(파일 거절 · 시작 실패) 오류를 남기고 프로세스를 끝낸다 — 재생 파일 거절은 `LoadError`, 기록 시작 실패는 `Failed`.
         */
        void startLaunchRequest();
        /** @brief 명령줄 재생(`-replayExit`)이면 끝내 달라고 요청합니다. 끝까지 같았으면(@p bReachedEnd) `Passed`, 아니면 `Failed` 다. */
        void finishLaunchPlayback( bool bReachedEnd );
        /** @brief 명령줄 기록(`-replayRecord`)을 마쳐 그 파일에 씁니다. 쓰지 못하면 오류를 남기고 false 입니다. 기록 칸은 비운다. */
        [[nodiscard]] bool writeLaunchRecord();
        /** @brief 자유 시점이 켜져 있고 재생 카메라가 없으면(처음 · 키 복원 뒤) 기억한 자리에 세웁니다. 세우지 못하면 자유 시점을 끕니다. */
        void spawnFreeCamera();
        /** @brief 재생 카메라를 없애고 컷 자리와 조작 맵을 놓습니다. 장면이 바뀌었으면 사라진 장면을 만지지 않습니다. */
        void destroyFreeCamera();
        /** @brief 자유 시점이 켜져 있으면 이번 프레임 조작을 재생 카메라에 적용합니다. */
        void moveFreeCamera();
        /** @brief 기억한 자유 시점 포즈를 재생 카메라에 씁니다. 카메라가 없으면(키 복원 직후) 할 일이 없습니다. */
        void applyFreeCameraPose();

    private:
        IGameStateHost&           _instance;
        const GameSceneSubsystem& _sceneFlow;
        unique_ptr<Recording>     _pRecording; ///< 기록 중이 아니면 비었다
        unique_ptr<Playback>      _pPlayback;  ///< 틀고 있지 않으면 비었다
        WorldSeedSink             _seedSink;
        AbsolutePath              _launchRecordPath;      ///< 명령줄 기록을 시작했으면 끝날 때 쓸 파일(`-replayRecord`)이다. 아니면 비었다
        uint32                    _launchRecordTickLimit; ///< 이 틱 수를 기록하면 쓰고 끝낸다(`-replayRecordTicks`). 0 이면 게임이 끝날 때 쓴다
        ReplayPlaybackEnd         _lastPlaybackEnd;
        string                    _lastDivergedObjects; ///< `getLastDivergedObjects`
        uint8                     _bLaunchPending : 1;  ///< 명령줄 요청을 아직 걸지 않았다(첫 씬을 기다린다)
        uint8                     _bExitAfterPlay : 1;  ///< 명령줄 재생이 끝나면 프로세스를 끝낸다(`-replayExit`)
    };
} // namespace sw
