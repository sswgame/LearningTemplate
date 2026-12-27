/**
 * @file AutosaveController.h
 * @brief 자동 저장 정책을 정의합니다.
 * @details 언제(간격, 지역 이동, 체크포인트, 보스 앞, 종료) 어느 슬롯(순환 슬롯)에 저장하는지와 체크포인트로 되돌리는 방법을 정한다. UI 는 없다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    struct LocalStoreCompletion;
    struct SaveEnvelope;

    class LocalStoreSubsystem;
    class SaveBlockList;
    class XMLCatalogRoot;
    class XMLNode;

    /** @brief 자동 저장을 부른 까닭입니다. 슬롯 정보에 함께 적히며, 목록 UI 와 체크포인트 되돌리기가 이것으로 슬롯을 고릅니다. */
    ENUM()
    enum class AutosaveTrigger : uint8
    {
        Interval = 0, ///< 정한 간격이 지났다
        AreaChanged,  ///< 지역 · 맵을 옮겼다
        Checkpoint,   ///< 체크포인트에 닿았다(되돌리기의 기준)
        BeforeBoss,   ///< 보스 방 · 큰 싸움 앞
        Quit,         ///< 게임을 끈다
        Manual,       ///< 게임 코드가 직접 불렀다
    };

    /**
     * @struct AutosaveRules
     * @brief 자동 저장 정책의 수치입니다. 빠진 속성은 기본값을 씁니다.
     * @code
     *     <Autosave interval="300" minimumGap="30" slots="3" group="autosave" prefix="slot"
     *               areaChange="true" checkpoint="true" beforeBoss="true" quit="true"/>
     * @endcode
     */
    REFLECT()
    struct SW_GAME_API AutosaveRules
    {
        REFLECT_BODY();

        /** @brief 데이터 종류 이름입니다(팩 매니페스트의 `<Data type>` 줄). */
        static constexpr const utf8* kDataType = "autosave";
        /** @brief 이 에셋 종류입니다(등록은 `AutosaveDataRegistration.cpp` 의 줄이 로더를 더한다). 게임 인스턴스가 공유 캐시의 쥐어 둔 한 벌을 받는다 — 다시 설 때 파일이 그대로면 다시 읽지 않는다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        /** @brief 로컬 저장 슬롯 그룹입니다(`ILocalStore` 슬롯 이름 규칙의 그룹 - `[0-9a-z_.-]`). 자리(사용자 데이터 폴더)는 `LocalStoreSubsystem` 가 정한다 */
        PROPERTY( DefaultName )
        string _group{ "autosave" };
        PROPERTY( DefaultName )
        string _prefix{ "slot" }; ///< 슬롯 이름의 접두사. 슬롯은 `<그룹>/<접두사><번호>`, 기록은 그 뒤에 `.info` 다
        PROPERTY( Min = 0.0, Units = s )
        Duration _interval{ Duration::fromSeconds( 300 ) }; ///< 간격 자동 저장(초, 플레이 시간). 0 이면 끈다
        PROPERTY( Min = 0.0, Units = s )
        Duration _minimumGap{ Duration::fromSeconds( 30 ) }; ///< 두 자동 저장 사이의 최소 간격(초). 종료 · 직접 부른 것은 이 간격을 무시한다
        PROPERTY( Name = "slots", Min = 1, Max = 64 )
        int32 _slotCount{ 3 }; ///< 순환해 쓰는 슬롯 수(1..64). 새 저장은 가장 새 슬롯을 건드리지 않는다
        PROPERTY( Name = "areaChange" )
        uint8 _bOnAreaChange : 1; ///< 지역 이동에 저장한다
        PROPERTY( Name = "checkpoint" )
        uint8 _bOnCheckpoint : 1; ///< 체크포인트에 저장한다
        PROPERTY( Name = "beforeBoss" )
        uint8 _bOnBeforeBoss : 1; ///< 보스 앞에 저장한다
        PROPERTY( Name = "quit" )
        uint8 _bOnQuit : 1; ///< 종료에 저장한다

        AutosaveRules();

        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} );
        /** @brief 슬롯 번호의 로컬 저장 슬롯 이름입니다(`autosave/slot0`). */
        string makeSlotName( int32 slot ) const;
        /** @brief 슬롯 번호의 기록 슬롯 이름입니다(`autosave/slot0.info`). */
        string makeInfoSlotName( int32 slot ) const;

    private:
        [[nodiscard]] bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, AutosaveRules );

    /** @brief 슬롯 하나의 기록입니다. 상태 슬롯 바로 뒤에 기록 슬롯(`.info`)에 원자적으로 씁니다. */
    struct AutosaveSlotRecord
    {
        string          _slotName{};
        hashed_string   _label{};       ///< 지역, 체크포인트, 보스 이름
        uint64          _sequence{ 0 }; ///< 저장 순번. 클수록 새것이다
        float64         _playTime{ 0.0 };
        int32           _slot{ constant::invalid_index::kInt32 };
        AutosaveTrigger _trigger{ AutosaveTrigger::Manual };
    };

    /**
     * @class AutosaveController
     * @brief 자동 저장의 시점, 위치, 되돌리기를 맡습니다.
     * @details 상태 바이트를 만들고 되살리는 일은 게임이 넘긴 델리게이트(보통 `GameInstance::captureSnapshot` 과 `restoreSnapshot` 의 `SerializePurpose::SaveGame`)가 하고,
     *          슬롯 읽기 · 쓰기는 이 관리자가 로컬 저장소(`LocalStoreSubsystem`)에 맡긴다 - 게임 스레드는 디스크를 기다리지 않는다.
     *          언리얼과 유니티에는 자동 저장 정책이 없어서 게임마다 만든다. 이 클래스는 그 정책을 장르와 무관하게 줄인 것이다.
     *          - 요청(`requestSave`, `reachCheckpoint`)은 쌓였다가 `update` 에서 하나로 합쳐 저장한다.
     *            한 프레임에 지역 이동과 체크포인트가 겹쳐도 저장은 한 번이며, 더 중요한 까닭(체크포인트, 보스, 지역, 간격 순)이 슬롯 기록에 남는다.
     *          - 세이브 막기 문(`SaveBlockList` — 씬 전환, 연출, 깨진 복원이 범위형으로 건다)이 막혀 있으면 요청은 기다렸다가 풀린 뒤 저장한다.
     *            종료(`notifyQuit`)는 기다리지 않으므로 막혀 있으면 저장하지 않는다 — 반쯤 선 씬을 쓰느니 마지막 좋은 슬롯을 남긴다.
     *          - 순환 슬롯: 새 저장은 가장 새 슬롯의 다음 슬롯에 쓴다. 슬롯 쓰기가 원자적이고 가장 새 슬롯은 건드리지 않으므로, 저장 도중 꺼져도 마지막 좋은 저장이 남는다.
     *            슬롯 기록(`.info`)은 상태 슬롯 바로 뒤에 맡긴다(저장소가 맡은 순서로 쓴다 - 끝낼 때 맡긴 종료 저장도 기록까지 남는다).
     *            상태 쓰기가 실패하면 그 슬롯의 기록은 옛 내용(원자 쓰기로 남은 옛 상태)을 새 순번으로 가리킬 수 있다 - 읽기 실패와 같게 다음 저장이 덮는다.
     *          - 쓰기를 맡긴 저장 하나가 끝날 때까지(완료) 다음 저장은 기다린다. 저장 수 · 마지막 슬롯은 완료에서 바뀐다.
     *          - 되돌리기: `restoreLatest` 는 가장 새 슬롯을, `restoreCheckpoint` 는 가장 새 체크포인트 슬롯을 읽기를 맡기고, 끝나면 불러오기 델리게이트에 바이트를 넘긴다.
     *            적용은 비동기일 수 있다 — 게임은 세이브가 찍은 씬으로 옮긴 뒤 적용하고(감사 G-7, 슬롯 불러오기와 같은 길) 끝을 완료 함수로 알린다. 체크포인트 표시는 그 끝에서 한다.
     *            되돌리기 하나가 끝날 때까지(읽기 · 적용) 다음 되돌리기는 false 다.
     *          첫 프레임(`update`)에 슬롯 기록 읽기를 맡겨 순번과 다음 슬롯을 잇는다. 다 읽을 때까지(`isScanning`) 저장 요청은 기다리고 되돌리기는 false 다.
     */
    class SW_GAME_API AutosaveController
    {
    public:
        /** @brief 지금 상태를 바이트로 만들고 그 진행의 플레이 시간(초)을 @p outPlayTime 에 적습니다. 성공하면 true 입니다. */
        using SaveDelegate = Delegate<bool( vector<uint8>& outBytes, float64& outPlayTime )>;
        /** @brief 되살리기의 끝을 알립니다(성공이면 true). 불러오기 델리게이트가 받은 되살리기마다 한 번 부른다. */
        using RestoreCompletedFunction = Delegate<void( bool bRestored )>;
        /**
         * @brief 슬롯 @p slot 을 읽어 되살리기를 맡습니다 — 수동 불러오기와 같은 길이다(언리얼 `AsyncLoadGameFromSlot` 의 완료 델리게이트 · 유니티 `AsyncOperation.completed` 자리).
         * @details 받았으면 true 이고 끝은 @p onCompleted 로 알린다 — 바로 적용했으면 안에서, 씬을 옮겨 적용하면 그 뒤에. 받지 않았으면 false 이고 @p onCompleted 를 부르지 않는다(실패로 친다).
         */
        using LoadDelegate = Delegate<bool( const string& slot, const RestoreCompletedFunction& onCompleted )>;

        AutosaveController();

        /**
         * @brief 정책, 로컬 저장소, 막기 문, 델리게이트를 두고 슬롯 기록 읽기를 맡겨 순번을 잇습니다. 타이머와 요청은 비웁니다.
         * @param store 빌려 쓴다(이 관리자보다 오래 산다 - 보통 게임 인스턴스의 `LocalStoreSubsystem`). 맡긴 요청의 구독은 이 관리자가 들어, 먼저 사라지면 콜백이 불리지 않는다.
         * @param saveBlockList 빌려 쓴다(이 관리자보다 오래 산다 - 게임 인스턴스의 `SaveBlockList`). 막혀 있는 동안 저장하지 않는다.
         * @return 슬롯 수가 1..64 밖이거나 간격 · 최소 간격이 음수이거나 그룹 · 접두사가 슬롯 이름 규칙을 어기면 오류를 남기고 false 입니다(가까운 값으로 맞추지 않는다).
         *         그러면 상태는 그대로입니다. XML 읽기(`load`)는 같은 범위를 읽을 때 이미 거절한다.
         */
        [[nodiscard]] bool initialize( const AutosaveRules& settings, LocalStoreSubsystem& store, const SaveBlockList& saveBlockList, const SaveDelegate& onSave, const LoadDelegate& onLoad );
        /** @brief 플레이 시간을 넘기고(간격 저장), 쌓인 요청을 막기가 없을 때 하나로 저장합니다. 게임 업데이트에서 부릅니다. */
        void update( GameSeconds deltaTime );

        /** @brief 자동 저장을 요청합니다. 그 까닭이 정책에서 꺼져 있으면 무시합니다. 다음 `update` 가 저장합니다. */
        void requestSave( AutosaveTrigger trigger, const hashed_string& label = hashed_string{} );
        /** @brief 체크포인트에 닿았습니다. 같은 체크포인트에 다시 닿으면 저장하지 않습니다. */
        void reachCheckpoint( const hashed_string& checkpointID );
        /** @brief 게임을 끕니다. 정책이 켜 두었고 막혀 있지 않으면 최소 간격에 상관없이 지금 저장을 맡기며, 맡겼으면 true 입니다(끝은 저장소의 종료가 기다린다). */
        bool notifyQuit();
        /** @brief 지금 저장을 맡깁니다. 최소 간격과 정책은 무시하고 막기는 지킵니다. 맡겼으면 true 입니다. */
        [[nodiscard]] bool saveNow( AutosaveTrigger trigger, const hashed_string& label = hashed_string{} );
        /**
         * @brief 부르는 쪽이 같은 틱에 찍어 둔 세이브 봉투 @p envelope(그 진행의 플레이 시간 포함)로 지금 저장을 맡깁니다. 규칙은 `saveNow` 와 같다.
         * @details 같은 상태를 한 번 더 찍지 않으려는 자리다 — 넷 세션 앞의 되돌아올 자리와 미니게임 앞의 덮인 씬 세이브가 이미 같은 봉투를 찍는다.
         *          세이브 목적이 형식(`SaveEnvelope`)에 실려 있어 다른 목적으로 찍은 바이트는 넘길 수 없다.
         */
        [[nodiscard]] bool saveCaptured( AutosaveTrigger trigger, const hashed_string& label, SaveEnvelope&& envelope );

        /** @brief 막기 문이 막혀 있으면 true 입니다 — 요청은 기다린다. 막기는 문(`SaveBlockList::block`)에 범위형으로 건다. */
        bool isBlocked() const;

        /** @brief 가장 새 슬롯 읽기를 맡깁니다. 슬롯이 없거나 기록을 읽는 중이거나 앞 되돌리기가 끝나지 않았으면 false 입니다. 읽은 바이트는 불러오기 델리게이트가 받고, 실패는 알립니다. */
        [[nodiscard]] bool restoreLatest();
        /** @brief 가장 새 체크포인트 슬롯 읽기를 맡깁니다(없으면 false). 되살리면 그 체크포인트에 다시 서도 저장하지 않습니다. */
        [[nodiscard]] bool restoreCheckpoint();

        /** @brief 슬롯 기록을 순번이 큰 것(새것)부터 담습니다. */
        void collectSlots( vector<AutosaveSlotRecord>& outListSlot ) const;
        /** @brief 가장 새 슬롯을 반환합니다. @p trigger 를 주면 그 까닭의 슬롯 중에서 고르며, 없으면 nullptr 입니다. */
        const AutosaveSlotRecord* findLatestSlot( optional<AutosaveTrigger> trigger = nullopt ) const;

        /**
         * @brief 진행이 통째로 바뀌었습니다(세이브를 적용했다 · 다른 게임을 시작한다). 앞 진행의 마지막 체크포인트 · 쌓인 요청 · 간격 시계를 잊습니다.
         * @details 잊지 않으면 되돌린 진행에서 같은 체크포인트에 다시 닿아도 저장하지 않고, 앞 진행의 요청이 새 진행을 그 까닭 · 이름으로 저장한다.
         */
        void resetProgress();
        /** @brief 게임을 처음부터 시작합니다(타이틀로 · 시작) — 진행을 잊고, 끝나지 않은 되돌리기를 잊습니다. */
        void beginNewGame();

        bool hasPendingRequest() const { return _bPending == SW_TRUE; }
        /** @brief 맡긴 되돌리기(슬롯 읽기 또는 게임의 적용)가 아직 끝나지 않았으면 true 입니다. */
        bool isRestoring() const { return _restoringSlot.empty() == false; }
        /** @brief 시작 때 맡긴 슬롯 기록 읽기가 아직 남았으면 true 입니다. */
        bool isScanning() const { return _scanPendingCount > 0; }
        /** @brief 맡긴 저장(상태 슬롯 쓰기)이 아직 끝나지 않았으면 true 입니다. */
        bool                 isSaving() const { return _saveRequest.isActive(); }
        AutosaveTrigger      getPendingTrigger() const { return _pendingTrigger; }
        const hashed_string& getLastCheckpointID() const { return _lastCheckpointID; }
        uint32               getSaveCount() const { return _saveCount; }
        const AutosaveRules& getSettings() const { return _settings; }

    private:
        bool isTriggerEnabled( AutosaveTrigger trigger ) const;
        /** @brief 저장 · 슬롯 기록 읽기 · 되돌리기 중 하나가 아직 끝나지 않아 새 저장을 맡길 수 없으면 true 입니다. */
        bool isBusy() const;
        /** @brief 저장소와 슬롯이 섰으면 true 입니다(`initialize` 를 지났다). */
        bool isStoreReady() const;
        /** @brief 저장 델리게이트로 상태를 만들어 `submitSave` 로 맡깁니다. */
        bool performSave( AutosaveTrigger trigger, const hashed_string& label );
        /** @brief 상태 @p stateBytes 를 다음 슬롯에 쓰기를 맡기고, 바로 뒤에 슬롯 기록 쓰기를 맡깁니다. */
        bool submitSave( AutosaveTrigger trigger, const hashed_string& label, vector<uint8>&& stateBytes, float64 playTime );
        /** @brief 슬롯 기록 읽기를 모두 맡깁니다. */
        void scanSlots();
        /** @brief @p pSlot 의 상태 슬롯 읽기를 맡깁니다. */
        [[nodiscard]] bool submitRestore( const AutosaveSlotRecord* pSlot, bool bCheckpoint );
        void               onSlotWritten( const LocalStoreCompletion& completion );
        void               onInfoWritten( const LocalStoreCompletion& completion );
        void               onInfoRead( const LocalStoreCompletion& completion );
        /** @brief 게임이 되살리기를 끝냈습니다(`RestoreCompletedFunction`). 성공한 체크포인트 되돌리기면 그 체크포인트를 지난 것으로 둡니다. */
        void                      onRestoreCompleted( bool bRestored );
        [[nodiscard]] static bool writeSlotInfo( const AutosaveSlotRecord& info, vector<uint8>& outBytes );
        [[nodiscard]] static bool readSlotInfo( const vector<uint8>& bytes, AutosaveSlotRecord& outInfo );
        static int32              getTriggerPriority( AutosaveTrigger trigger );

    private:
        AutosaveRules              _settings;
        SaveDelegate               _onSave;
        LoadDelegate               _onLoad;
        LocalStoreSubsystem*       _pStore;         ///< 빌려 쓴다(`initialize`)
        const SaveBlockList*       _pSaveBlockList; ///< 빌려 쓴다(`initialize`)
        vector<AutosaveSlotRecord> _listSlot;       ///< 슬롯 번호마다 하나다. 기록이 없으면 `_sequence` 가 0 이다
        AutosaveSlotRecord         _savingSlot;     ///< 쓰기를 맡긴 저장의 기록(완료에서 `_listSlot` 에 오른다)
        hashed_string              _pendingLabel;
        hashed_string              _lastCheckpointID;
        hashed_string              _restoringCheckpointID; ///< 읽기를 맡긴 체크포인트 되돌리기(비면 가장 새 슬롯 되돌리기)
        string                     _restoringSlot;         ///< 게임이 적용 중인 되돌리기의 슬롯(비면 없음) — 완료가 비운다
        float64                    _clock;                 ///< 최소 간격을 재는 시계(게임 시간을 쌓는다 — 진행을 바꿔도 뒤로 가지 않는다)
        float64                    _lastSaveTime;          ///< 마지막 자동 저장의 시계(음수면 아직 없음)
        Countdown                  _intervalTimer;         ///< 다음 간격 저장까지 남은 시간(마지막 저장부터 잰다)
        uint64                     _nextSequence;
        uint32                     _saveCount;
        int32                      _scanPendingCount; ///< 아직 끝나지 않은 슬롯 기록 읽기 수
        AutosaveTrigger            _pendingTrigger;
        uint8                      _bPending;
        uint8                      _bSaving;         ///< 상태 델리게이트 안이다. 그 안에서 부른 요청은 쌓기만 한다
        vector<Subscription>       _listScanRequest; ///< 슬롯 기록 읽기 구독
        Subscription               _saveRequest;     ///< 상태 슬롯 쓰기 구독(끝나면 꺼진다)
        Subscription               _infoRequest;     ///< 슬롯 기록 쓰기 구독
    };
} // namespace sw
