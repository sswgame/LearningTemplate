/**
 * @file SaveGameSubsystem.h
 * @brief 게임 상태 세이브 슬롯 — 슬롯에 저장 · 불러오기를 맡기고, 다른 씬의 세이브는 그 씬을 연 뒤 적용하며, 깨진 복원 뒤의 세이브 막기를 듭니다.
 * @details 게임 인스턴스의 수명주기 · 프레임 순서와 정책이 다르다(비동기 요청 · 씬 이동 · 저장 막기) — 인스턴스는 봉투를 찍고 되살리기만 하고(`captureSnapshot` · `restoreSnapshot`)
 *          무엇을 언제 어느 슬롯에 쓰는지는 여기서 정한다. 언리얼 `UGameplayStatics::AsyncSaveGameToSlot` 을 부르는 게임 인스턴스 서브시스템 자리다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GameSettings;
    struct LocalStoreCompletion;

    class IGameStateHost;
    class SaveBlockList;
    class Scene;
    class SubsystemCollection;

    /**
     * @class SaveGameSubsystem @brief 게임 인스턴스 서브시스템입니다(`GameInstanceSubsystem::findSubsystem<SaveGameSubsystem>()`). 파일 머리말 참고. 게임 스레드에서만 쓴다.
     * @details 반사는 개발 도구가 감시 값 · 개발 명령을 이름으로 찾게 하려는 것이다(`FUNCTION( DevCommand )` · `PROPERTY( Watch )`, `ReflectedDevEntrySubsystem`) — 형식 이름이 `kSubsystemName` 과 같아야 한다.
     */
    REFLECT()
    class SW_GAME_API SaveGameSubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 세이브 슬롯(플랫폼)
        SW_SUBSYSTEM_NAME( "SaveGameSubsystem", MemoryTag::Game );

        /** @brief 세이브 적용의 끝을 받습니다(성공이면 true) — 자동 저장 되돌리기의 완료(`AutosaveController::RestoreCompletedFunction`)가 여기 온다. */
        using AppliedFunction = Delegate<void( bool bRestored )>;

        /** @brief 넷 다 빌린다 — 게임 인스턴스가 이 서브시스템과 게임 범위를 소유하고, 막기 문은 게임 범위보다 먼저 서고 늦게 진다. */
        SaveGameSubsystem( IGameStateHost& owner, SubsystemCollection& gameScope, const GameSettings& settings, SaveBlockList& saveBlockList );
        ~SaveGameSubsystem() override;

        SaveGameSubsystem( const SaveGameSubsystem& )            = delete;
        SaveGameSubsystem& operator=( const SaveGameSubsystem& ) = delete;

        /** @brief 씬을 기다리던 세이브를 잊습니다(맡긴 쓰기는 `LocalStoreSubsystem::stopSubsystem` 이 끝낸다). */
        void shutdownSubsystem() override;
        /** @brief 씬 흐름 · 로컬 저장소 위에 선다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        /**
         * @brief 씬과 게임 상태 전체를 로컬 저장 슬롯 @p slot 에 맡깁니다(`LocalStoreSubsystem` - 게임 스레드는 디스크를 기다리지 않는다). 비우면 기본 슬롯(`GameSettings::_defaultSaveSlot`)입니다.
         * @details 슬롯 이름은 `ILocalStore::isValidSlotName` 규칙이다(`save/slot0`). 언리얼 `UGameplayStatics::AsyncSaveGameToSlot` 자리다.
         *          슬롯이 정해졌으면 쓰기가 끝난 뒤의 `update` 가(캡처가 실패하면 바로) 성공 · 실패와 함께 `SaveGameSavedEvent` 를 "game" 채널에 냅니다.
         * @return 쓰기를 맡겼으면 true 입니다. 슬롯이 없거나 틀리면 알리고 이벤트 없이 false, 캡처가 실패하면 실패 이벤트를 내고 false 입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "game.save", Tooltip = "Save the scene and game state to a save slot (empty: the default slot of gamesettings)" )
        bool save( string_view slot = {} );

        /**
         * @brief 로컬 저장 슬롯에서 씬과 게임 상태 전체를 불러오기를 맡깁니다. 비우면 기본 슬롯입니다.
         * @details 읽기가 끝나면 봉투 머리의 씬 정체를 본다. 지금 활성 씬이면 바로 복원하고, 다른 씬이면 `GameSceneSubsystem::requestSceneLoad` 으로 그 씬을 연 뒤
         *          (`SceneLoadCompletedEvent` 바로 뒤) 복원한다(감사 G-7 — 언리얼 게임은 세이브의 맵으로 `OpenLevel` 한 뒤 적용한다). 어느 쪽이든 끝에 성공 · 실패와 함께
         *          `SaveGameLoadedEvent` 를 "game" 채널에 냅니다.
         *          플레이어가 고른 이동 하나다(`GameSceneSubsystem::beginSessionTravel`) — 앞의 불러오기를 물리고, 끝나기 전에 타이틀로 나가거나 다른 슬롯을 고르면 물린다(`_bSuperseded`).
         *          @p onApplied 가 묶였으면 끝에 성공 여부로 부른다(자동 저장 되돌리기가 쓴다). 언리얼 `AsyncLoadGameFromSlot` 처럼 완료 콜백은 같은 입구의 인자다.
         * @return 읽기를 맡겼으면 true 입니다. 슬롯이 없거나 틀리거나 넷 세션이 열려 있으면 알리고 이벤트 없이 false 입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "game.load", Tooltip = "Load the scene and game state from a save slot (empty: the default slot of gamesettings)" )
        bool load( string_view slot = {}, const AppliedFunction& onApplied = {} );
        /** @brief 이 진행의 플레이 시간(초)입니다 — 세이브마다 봉투 머리에 실리고(`GameStateSnapshot::readSaveHeader`) 불러오면 그 시간부터 이어 센다. */
        float64 getPlayTime() const { return _playTime; }
        void    setPlayTime( float64 playTime ) { _playTime = playTime; }
        /** @brief 플레이 시간을 @p deltaTime 만큼 셉니다. 타이틀과 씬을 여는 동안은 세지 않습니다(게임 인스턴스가 프레임마다 부른다). */
        void updatePlayTime( GameSeconds deltaTime );
        /**
         * @brief 읽은 세이브 바이트를 적용합니다 — 슬롯 불러오기와 자동 저장 되돌리기가 함께 지나는 한 길(감사 G-7).
         * @details 옛 판 봉투는 먼저 이 빌드의 판으로 올린다(`GameStateSnapshot::upgradeEnvelope`). 봉투 머리의 씬 정체가 활성 씬이면 바로 복원하고, 다른 씬이거나 활성 씬이 서버의 월드이면 `GameSceneSubsystem::requestSceneLoad` 으로 그 씬을 연 뒤 복원한다. 끝에 `SaveGameLoadedEvent` 를 내고 @p onApplied 를 부른다.
         *          @p sessionTravel 이 물렸으면 적용하지 않고 물렸다고 알린다. 넷 세션이 열려 있으면 실패로 끝낸다.
         */
        void applySlot( const string& slot, vector<uint8> bytes, const AppliedFunction& onApplied, uint32 sessionTravel );
        /** @brief 복원이 씬을 비운 뒤 졌습니다(`GameInstance::readStateEnvelope`) — 세이브 막기를 걸고, 세이브 목적이면 씬을 디스크에서 다시 엽니다. */
        void notifySceneBroken( SerializePurpose purpose );
        /** @brief 복원이 성공했습니다 — 깨진 씬이 덮였으니 막기를 풉니다. */
        void notifySceneRestored();
        /**
         * @brief 세이브 막기 문(`SaveBlockList`)이 들렸으면 true 입니다(씬 로드 · 깨진 복원 · 연출).
         * @details 막기는 씬 로드(워커)와 세이브 읽기(저장소)의 끝을 따라 풀리므로 벽시계 감시 값이다. 활동 수는 없다(셀 수 있는 일의 양이 아니라 게임 상태가 푸는 문이다).
         */
        FUNCTION( Watch = "Save.Blocked", Clock = Wall, Tooltip = "1 while the running game's save gate refuses saving (scene loading, broken restore, cutscene)" )
        bool isSaveBlocked() const;
        /**
         * @brief 성공한 슬롯 쓰기 수 · 읽기(복원까지) 수입니다. 로컬 저장소의 완료(디스크 워커)와 씬 로드의 끝을 따라 오르므로 벽시계 감시 값이다 — 프레임 · 게임 초 시한의 대기는 시나리오 읽기 오류다.
         * @details 필드의 `PROPERTY( Watch )` 는 시계를 적지 못해(`Clock` 은 FUNCTION 의 키다) 함수로 올린다. 활동 수는 없다(요청 하나가 곧 끝이다).
         */
        FUNCTION( Watch = "Save.Written", Clock = Wall, Tooltip = "Game state save slots written successfully by the running game" )
        uint32 getWrittenSlotCount() const { return _writtenSlotCount; }
        FUNCTION( Watch = "Save.Loaded", Clock = Wall, Tooltip = "Game state save slots read and restored successfully by the running game" )
        uint32 getLoadedSlotCount() const { return _loadedSlotCount; }

    private:
        /** @brief 세이브 슬롯 이름(비면 기본 슬롯)을 정합니다. 없거나 슬롯 이름 규칙을 어기면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryResolveSlot( string_view slot, string& outSlot ) const;
        /** @brief 세이브 쓰기 완료입니다 - `SaveGameSavedEvent` 를 냅니다. */
        void onSlotWritten( const LocalStoreCompletion& completion );
        /** @brief 세이브 읽기 완료입니다 - 형식을 확인하고 `applySlot` 에 넘깁니다. */
        void onSlotRead( const LocalStoreCompletion& completion, const AppliedFunction& onApplied, uint32 sessionTravel );
        /**
         * @brief 찍은 씬이 활성이 됐습니다(그 내용이 시작하기 앞, `GameSceneSubsystem::SceneActivatedFunction`) — 기다리던 세이브를 그 씬에 풀고 결과를 `PendingSlotRestore::_bRestored` 에 적습니다.
         * @details 끝 알림(`onSaveSceneLoaded`)에서 풀면 문서 내용이 시작해 한 프레임 돈 뒤 지워지고 세이브의 내용이 또 시작한다(미니게임에서 돌아올 때와 같은 모양). 물린 불러오기는 풀지 않는다.
         */
        void restoreLoadedScene( uint32 sessionTravel );
        /** @brief 찍은 씬이 열린 뒤입니다(`GameSceneSubsystem::requestSceneLoad`) — 그 씬에 푼 결과(`restoreLoadedScene`)로 `SaveGameLoadedEvent` 를 냅니다. @p pScene 이 nullptr 이면 실패로 알린다. */
        void onSaveSceneLoaded( Scene* pScene, uint32 sessionTravel );
        /** @brief 성공한 읽기 수를 세고 `SaveGameLoadedEvent` 를 낸 뒤 @p onApplied 가 묶였으면 부릅니다. */
        void publishSlotLoaded( const string& slot, bool bLoaded, const AppliedFunction& onApplied, uint32 sessionTravel );
        /** @brief 봉투를 지금 활성 씬에 풀고, 성공하면 그 세이브의 플레이 시간부터 이어 셉니다. */
        [[nodiscard]] bool restoreSlot( const string& slot, const vector<uint8>& bytes );
        /** @brief 교체에서 진 복원 뒤 활성 씬을 그 에셋에서 다시 엽니다. 에셋이 없거나 요청이 실패하면 알리고 막기는 남는다. */
        void reopenBrokenScene();
        /** @brief 깨진 씬이 다시 열린 뒤입니다 — 섰으면 깨진 복원의 세이브 막기를 풉니다. */
        void onBrokenSceneReopened( Scene* pScene );
        /** @brief 끝난(꺼진) 세이브 요청 구독을 걷고 @p request 를 듭니다. */
        void holdSlotRequest( Subscription request );

    private:
        IGameStateHost&      _owner;
        SubsystemCollection& _gameScope; ///< 형제 서브시스템(씬 흐름 · 로컬 저장소 · 미니게임 흐름)을 찾는 게임 범위
        const GameSettings&  _settings;
        SaveBlockList&       _saveBlockList;
        vector<Subscription> _listSlotRequest; ///< 맡긴 세이브 쓰기 · 읽기의 완료 구독(끝난 것은 꺼져 다음 요청이 걷는다)
        /** @brief 찍은 씬이 열리기를 기다리는 세이브 하나입니다(`onSlotRead` → `restoreLoadedScene` → `onSaveSceneLoaded`). */
        struct PendingSlotRestore
        {
            string          _slot;               ///< 읽은 슬롯 이름
            vector<uint8>   _bytes;              ///< 읽은 봉투 바이트(`restoreLoadedScene` 이 풀며 꺼낸다)
            uint32          _sessionTravel;      ///< 이 불러오기의 이동 번호(`GameSceneSubsystem::beginSessionTravel`)
            AppliedFunction _onApplied;          ///< 적용의 끝을 받을 함수(자동 저장 되돌리기 — 슬롯 불러오기는 묶지 않는다)
            bool            _bRestored{ false }; ///< 찍은 씬이 활성이 된 자리에서 봉투를 풀었다(`restoreLoadedScene`)
        };
        optional<PendingSlotRestore> _pendingSlotRestore; ///< 씬을 옮기는 중인 세이브(없으면 없음) — 하나만 둔다, 겹친 불러오기는 거절한다
        /**
         * @brief 마지막 복원이 교체 중에 졌다 — 씬은 비워져 일부만 섰다. 다음 성공한 복원까지 세이브를 막는다(감사 P0-6).
         * @details 예전에는 실패를 경고만 하고 간격 자동 저장(예: 300 초 · 슬롯 셋)이 깨진 씬을 15 분 안에 모든 슬롯에 썼다. 수동 · 간격 · 종료 저장이 모두
         *          `captureSnapshot( SaveGame )` 한 곳을 지나므로 거기서 문(`_saveBlockList`)을 본다.
         */
        Subscription _brokenRestoreBlock;
        float64      _playTime; ///< 이 진행의 플레이 시간(초)
        Duration     _awayTime; ///< 지금 적용한 세이브를 쓴 뒤 게임이 꺼져 있던 시간
        // 성공한 슬롯 쓰기 · 읽기(복원까지) 수다(`getWrittenSlotCount` · `getLoadedSlotCount`). 세이브 찍기 시간은 프로파일러 구간으로 잰다.
        uint32 _writtenSlotCount;
        uint32 _loadedSlotCount;
    };
} // namespace sw
