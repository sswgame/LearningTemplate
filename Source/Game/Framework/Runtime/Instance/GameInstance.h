/**
 * @file GameInstance.h
 * @brief IGame 의 공통 수명주기와 GamePack 배선을 맡고, 상태 스냅샷 봉투(`GameStateSnapshot`)에 수명주기 훅을 끼워 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/Flow/IGame.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"
#include "Game/Framework/Runtime/Base/Save/SaveBlockList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ContentPreparationKey;
    struct TypeInfo;

    class AppearanceDatabase;
    class AppearanceDataWatcher;
    class AutosaveController;
    class FrameTimeBudget;
    class ScopedGameFeature;
    class LocalStoreSubsystem;
    class IGameStateHost;
    class GameObjectManager;
    class ItemCatalog;
    class NetMessageChannel;
    enum class StateRestoreProgress : uint8; // Game/Framework/Runtime/Base/Save/IGameStateHost.h
    enum class WindowLifecycleEvent : uint8; // Engine/Platform/Window/GenericWindow.h

    // ------------------------------------------------------------------------------
    // 1) GameInstance — 수명주기는 여기, 파생은 훅만
    //    파생은 configureGamePack 과 on* 훅을 오버라이드한다(예: HubGame)
    // ------------------------------------------------------------------------------
    /**
     * @brief IGame 수명주기를 고정하고 팩 설정 및 런타임 상태 스냅샷 직렬화를 지원합니다.
     * @details 프로세스당 하나만 돈다. 게임 범위의 지금 범위(`GameInstanceSubsystem::findGameScope`)와 서비스 창구는 프로세스에 하나라, 인스턴스 둘이 함께 서면 뒤의 것이 앞의 조회를
     *          덮는다. 호스트는 옛 인스턴스를 내린 뒤 새 것을 세우고(리로드 · 재시작), 이미 하나가 돌 때 `initialize` 는 아무것도 걸지 않고 거절한다(언리얼 `UGameInstance` 하나와 같은 자리).
     *          여러 월드 · 병렬 게임 테스트가 실제로 필요해지면 그때 게임 컨텍스트를 호출 경계로 넘기도록 바꾼다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API GameInstance : public IGame
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 세이브 찍기(`captureSnapshot( SaveGame )`)의 프로파일러 구간 이름입니다. 감시 값 `Save.CaptureMs` · `Save.CapturePeakMs`(GameFrameworkDev)가 같은 이름으로 읽는다. */
        static constexpr const utf8* kSaveCaptureScopeName = "GT.Save.capture";

        /** @brief 윈도우 · RHI · 팩 설정을 비운 채로 둡니다. 세이브 슬롯은 사용자 데이터 폴더의 로컬 저장소입니다. */
        GameInstance();
        /** @brief 파생 인스턴스가 정리할 수 있게 합니다. */
        ~GameInstance() override;

        /**
         * @brief configureGamePack 으로 팩 설정을 채우고 gamesettings 를 읽은 뒤 onInitialize 를 부릅니다.
         * @details 팩 루트는 게임 프리셋 `Config/Game/<게임>.json` 의 값이다(그 파일의 유일한 칸). gamesettings 를 못 읽으면 false 다(기본값 폴백 없음).
         *          읽은 `GameSettings` 는 게임 서비스(`GameInstanceSubsystem::findSubsystem<GameSettings>()`)로 등록하고, 다국어(`_localizationProject`)와
         *          게임플레이 입력 맵 묶음(`InputMapSourceList`)도 여기서 적용한다. 묶음이 깨졌으면 게임을 띄우지 않는다.
         *          커스텀 칸을 읽는 킷 코드는 이 서비스로 읽는다. 서비스로 등록하지 않으면 제품에서 늘 기본값을 쓴다.
         *          사운드 이벤트 라이브러리(`_audioEvents`)도 `onInitialize` 앞에 올리고 `shutdown` 이 내린다. 적었는데 못 읽거나 `onInitialize` 가 false 면 false 다
         *          (필수 데이터(`loadRequiredData`)를 못 읽은 게임은 뜨지 않는다).
         *          실패는 한 길로 되감는다: 어느 단계에서 멈추든 그때까지 세운 것을 `shutdown` 이 거둔다(게임 범위 · 서브시스템 · 보안 제공자 · 사운드 이벤트 · 외형 · 자동 저장,
         *          `onInitialize` 에 들어갔으면 `onShutdown`). 호스트의 모듈 절차는 실패한 인스턴스에 `shutdown` 을 부르지 않으므로(`ModuleInstanceUtil::createInstance`)
         *          되감기는 인스턴스의 일이다. 이미 다른 인스턴스가 돌면(프로세스당 하나) 아무것도 걸지 않고 false 다.
         */
        [[nodiscard]] bool initialize( GenericWindow* pWindow ) final;
        /**
         * @brief onShutdown 뒤에 `GameSettings` 서비스를 풀고 윈도우 · RHI 포인터를 끊습니다.
         * @details 세운 만큼만 내리고 두 번 불러도 된다 — 실패한 `initialize` 의 되감기와 호스트의 종료가 같은 함수다. 종료 저장은 다 선 인스턴스만 맡긴다.
         */
        void shutdown() final;
        /**
         * @brief 인스턴스 서브시스템과 `onUpdate` 로 한 프레임을 넘깁니다. 차례는 정의(GameInstance.cpp)의 주석 한 곳에 적는다.
         */
        void update( GameSeconds deltaTime ) final;

        // --------------------------------------------------------------------------
        // 런타임 상태 직렬화 / 스냅샷 (Dev HotReload & Shipping 체크포인트/세이브)
        // --------------------------------------------------------------------------
        /** @brief C-ABI(모듈 핫 리로드): 활성 씬과 파생 클래스의 커스텀 리플렉션 상태를 스냅샷 목적(`SerializePurpose::Snapshot`)의 통합 바이너리로 직렬화합니다. */
        [[nodiscard]] bool serializeState( vector<uint8>& outBytes ) override;

        /** @brief C-ABI(모듈 핫 리로드): 스냅샷 목적의 바이너리 버퍼에서 씬과 커스텀 리플렉션 상태를 복원합니다. */
        [[nodiscard]] bool deserializeState( const void* pInBuffer, uint32 size ) override;

        /**
         * @brief 서버의 월드를 떠나 세션을 열기 전 자리로 돌아갑니다 — 서버를 잃었고 다시 붙지 않는 게임이 세션을 닫은 뒤 부릅니다. 서버의 월드가 아니거나 다른 이동을 기다리면 아무 일도 없습니다.
         * @details 세션을 열 때 찍어 둔 자리가 있으면 그 씬을 새로 열어 되살리고(`SaveGameSubsystem::applySlot` — 세이브 불러오기와 같은 길), 없으면(실행 인자로 바로 붙었다 · 타이틀에서 붙었다) 또는
         *          되살리지 못하면 타이틀, 타이틀이 없는 게임은 입구 씬이다. 언리얼 `UEngine::HandleDisconnect` 는 기본 맵으로 보낸다 — 혼자 하던 진행이 있는 게임은 그 진행으로 돌려보낸다.
         */
        void leaveServerWorld();

        // --------------------------------------------------------------------------
        // 게임 인스턴스 서브시스템
        // --------------------------------------------------------------------------
        /**
         * @brief 이 인스턴스가 소유한 서브시스템 @p T 입니다(`ScreenTransitionSubsystem` · `LoadingScreenSubsystem` · `GameSceneSubsystem` · `LocalStoreSubsystem`). 생성 뒤에는 늘 있다.
         * @details 언리얼 `UGameInstance::GetSubsystem<T>()` 자리다. 게임 범위에 있으므로 키트는 인스턴스 없이 `GameInstanceSubsystem::findSubsystem<T>()` 로도 찾는다.
         *          화면 전환은 FadeOut → 실행 → FadeIn 을, 로딩 화면은 씬 로드 동안 gamesettings 의 `_loadingScreen` 문서를, 씬 흐름은 첫 씬 · 타이틀 요청과 로드 알림을 맡는다
         *          (파생 초기화 뒤 `startFirstScene` 이 `GameSceneSubsystem::requestFirstScene` 으로 첫 씬을 연다).
         *          네트워크 세션(`NetSessionSubsystem`)은 엔진 수명이라 여기 없다 — 키트와 게임은 `GameInstanceSubsystem::findSubsystem<NetSessionSubsystem>()` 의 라우터에 처리기를 단다.
         */
        template <class T>
        T& getSubsystem() const
        {
            return _gameScope.get<T>();
        }

    protected:
        /**
         * @brief 세이브 슬롯 저장소를 넘겨받아 만듭니다 — 이미 연 저장소(메모리 · 임시 폴더)는 기동이 다시 열지 않는다. 테스트가 사용자 데이터 폴더를 쓰지 않게 하는 자리다.
         */
        explicit GameInstance( unique_ptr<LocalStoreSubsystem> localStore );

        /** @brief 파생 클래스가 팩 루트 · 팩 설정을 설정합니다. */
        virtual void configureGamePack( GamePack& /*outConfig*/ ) {}
        /** @brief 팩의 gamesettings 를 `_gamePack` 으로 읽습니다. 실패하면 게임 초기화가 실패합니다(기본값으로 서지 않는다). 팩 없이 만드는 테스트만 XML 문자열(`loadFromDetachedText`)로 오버라이드합니다. */
        [[nodiscard]] virtual bool loadGameSettings();
        /**
         * @brief 콘텐츠 구성(켠 모드 등)을 정하는 파생 훅입니다. 네트워크 세션을 열기 전 · 첫 씬과 에셋을 읽기 전에 한 번 부릅니다. 실패하면 게임을 띄우지 않는다.
         * @details 구성을 정했으면 게임 범위에 `IContentConfiguration` 으로 건다 — 기동이 그 해시를 넷 와이어 버전에 섞고(구성이 다른 상대는 핸드셰이크에서 갈린다)
         *          세이브 봉투 머리에 적는다(`GameStateSnapshot`). 걸지 않으면 구성 없음이다. 구성을 바꾸는 입구는 @p token 을 받는다 — 이 훅 밖에서는 부를 수 없다.
         */
        [[nodiscard]] virtual bool onPrepareContent( const ContentPreparationKey& /*token*/ )
        {
            return true;
        }
        /**
         * @brief 이 게임이 복제하는 타입(`PROPERTY( Replicated )` 칸의 스냅샷 구조체)을 엔티티 타입 번호로 등록하는 파생 훅입니다. 네트워크 세션을 열기 전에 한 번 부릅니다.
         * @details 등록한 스키마 해시가 와이어 버전에 섞여(`NetSessionSubsystem::combineWireContent`) 칸 순서 · 범위가 다른 빌드는 핸드셰이크에서 갈린다. 실패하면 게임을 띄우지 않는다.
         */
        [[nodiscard]] virtual bool onRegisterReplicatedTypes( NetMessageChannel& /*outChannel*/ )
        {
            return true;
        }
        /** @brief 팩 설정을 읽은 뒤 부르는 파생 초기화 훅입니다. */
        virtual bool onInitialize() { return true; }
        /**
         * @brief 파생 초기화(`onInitialize`)가 통과한 뒤 첫 씬을 엽니다. 기본은 gamesettings 의 첫 씬입니다(`GameSceneSubsystem::requestFirstScene` — `-gv_firstScene` > 타이틀 씬 > 시작 맵).
         * @details 언리얼 `UGameInstance::StartGameInstance` 가 설정의 기본 맵을 여는 자리다 — 게임마다 `onInitialize` 끝에 같은 요청을 적지 않는다. 시작 맵은 gamesettings 의 필수 칸이라
         *          없으면 읽기에서 멈춘다(폴백 없음). 요청 실패는 씬 흐름이 알리고, 살아 있는 월드 위에 다시 선 인스턴스(핫 리로드)는 요청하지 않는다. 에디터가 자기 시작 씬을 열면
         *          그 요청이 뒤에 와서 이긴다. 첫 씬 대신 자기 장면을 세운 클라이언트 전용 부분(`IGameClientSubsystem::hasOwnFirstScene`)이 있으면 부르지 않는다.
         */
        virtual void startFirstScene();
        /** @brief 파생 종료 훅입니다. */
        virtual void onShutdown() {}
        /** @brief 파생 프레임 훅입니다. */
        virtual void onUpdate( GameSeconds /*deltaTime*/ ) {}

        // --------------------------------------------------------------------------
        // 파생 클래스 전용 상태 스냅샷 리플렉션 훅
        // --------------------------------------------------------------------------
        /** @brief 파생 클래스의 리플렉션 상태 TypeInfo 를 반환합니다(없으면 씬만 직렬화합니다). */
        virtual const TypeInfo* getStateTypeInfo() const { return nullptr; }
        /** @brief 파생 클래스의 상태 구조체 인스턴스 포인터를 반환합니다. */
        virtual void* getStateInstance() { return nullptr; }
        /** @brief 파생 클래스의 상태 구조체 const 인스턴스 포인터를 반환합니다. */
        virtual const void* getStateInstance() const { return nullptr; }

        /**
         * @brief 상태 스냅샷 역직렬화 직후에 부르는 복원 훅입니다.
         * @details 씬 오브젝트가 다시 서고 코덱이 있는 컴포넌트가 상태를 돌려받은 뒤에 불린다.
         */
        virtual void onAfterStateDeserialize() {}

        /**
         * @brief 이 인스턴스의 게임 범위에 객체(카탈로그 · 데이터베이스 — 보통 파생의 멤버)를 겁니다. `GameInstanceSubsystem::findSubsystem<T>()` 가 찾는다.
         * @details 범위는 이 인스턴스가 소유하므로 인스턴스가 내려가면 함께 풀린다 — 짝으로 풀 일이 없다. 같은 타입이 이미 걸려 있으면
         *          알리고 걸지 않는다(키트 둘이 같은 카탈로그 타입을 서비스로 쓰는 조립 — 나중 것이 앞 것을 소리 없이 덮지 않는다).
         * @return 걸었으면 true 입니다. 충돌이면 false 이고 부르는 쪽(`onInitialize`)은 그것을 초기화 실패로 돌려준다 — 키트가 다른 객체를 보며 도는 게임을 띄우지 않는다.
         */
        template <class T>
        [[nodiscard]] bool registerScopedSubsystem( T* pService )
        {
            if ( _gameScope.registerBorrowed( pService ) )
                return true;
            reportScopedSubsystemConflict( Hash::computeTypeKey<T>() );
            return false;
        }
        /** @brief 이 인스턴스의 게임 범위입니다(기동 뒤 `GameInstanceSubsystem::findGameScope()` 와 같다). */
        SubsystemCollection& getGameScope() { return _gameScope; }

        /**
         * @brief 필수 데이터 하나를 읽습니다. 자리는 팩 매니페스트가 종류 @p typeLabel 로 적은 줄이다(`GamePackDataUtil::tryMakeTypePath`). 팩은 이 게임 팩이고, gamesettings 의 `<RequiredData type pack>` 이 적은 종류만 그 팩(공용 `common` 등)이다.
         * @details 게임 코드는 경로를 적지 않는다. 카탈로그 자리의 기준은 팩 매니페스트 하나다.
         *          경로를 만들 수 없거나 @p load( path ) 가 false 면 종류 · 파일 · 이유를 오류로 남기고 false 를 돌려준다.
         *          `onInitialize` 는 그 false 를 그대로 돌려준다. 필수 데이터 없이 게임을 띄우지 않는다(모듈 초기화 실패로 기동이 멈춘다).
         */
        template <typename TLoad>
        [[nodiscard]] bool loadRequiredData( string_view typeLabel, TLoad&& load )
        {
            string path;
            if ( tryMakeRequiredDataPath( typeLabel, path ) == false )
                return false;
            if ( load( static_cast<const string&>( path ) ) )
                return true;
            reportRequiredDataFailure( typeLabel, AssetID{ path } );
            return false;
        }
        /**
         * @brief 멤버로 쥐는 카탈로그(@p outCatalog)를 받아 게임 범위에 겁니다. 다시 읽히면 `update` 가 범위의 칸도 새 판으로 바꿔 건다 — 찾는 쪽이 옛 판을 계속 보지 않게.
         * @details @p outCatalog 는 이 인스턴스의 멤버라 인스턴스와 수명이 같아야 한다(다시 걸기가 그 주소를 쥔다).
         *          값은 공유 캐시가 쥐어 둔다(`SharedAssetCache::loadRetained`) — 인스턴스가 다시 설 때 파일이 그대로면 다시 읽지 않는다.
         */
        template <class TCatalog>
        [[nodiscard]] bool loadRequiredCatalog( SharedAssetRef<TCatalog>& outCatalog )
        {
            if ( loadRequiredData( TCatalog::kDataType, [&outCatalog]( const string& path )
            {
                outCatalog = SharedAssetCache<TCatalog>::loadRetained( path );
                return outCatalog != nullptr;
            } ) == false )
                return false;
            if ( registerScopedSubsystem( outCatalog.get() ) == false ) // const 칸이다 — 찾는 쪽은 `GameInstanceSubsystem::findSubsystem<const TCatalog>()` 로 찾는다
                return false;
            followScopedSubsystem( outCatalog );
            return true;
        }
        /** @brief 게임 범위에 건 @p ref 의 칸을 다시 읽힌 판으로 따라 바꾸게 합니다(`update` 앞머리 — 틱 밖). @p ref 는 인스턴스보다 오래 살아야 한다. */
        template <class TCatalog>
        void followScopedSubsystem( const SharedAssetRef<TCatalog>& ref )
        {
            const SharedAssetRef<TCatalog>* const pRef = &ref;
            _listBoundCatalog.push_back( ref.snapshot() );
            _listFollowedService.push_back( SW_DELEGATE_LAMBDA( Delegate<void()>, [this, pRef]()
            {
                if ( _gameScope.rebindBorrowed( pRef->get() ) )
                    _listBoundCatalog.push_back( pRef->snapshot() ); // 밀려난 판도 쥔다 — 칸에서 찾은 날 포인터를 든 쪽(퀘스트 · 가방 · 평판)이 끊기지 않게
            } ) );
        }

        /** @brief 세이브 봉투 하나를 찍습니다 — 본문(`captureSaveBody`)에 지금 미니게임 칸 스택을 머리로 붙인다. `captureSnapshot( SaveGame )` 과 넷 세션 앞 저장이 쓴다. */
        [[nodiscard]] bool captureSaveEnvelope( SaveEnvelope& outEnvelope );
        /** @brief 쓰기 앞 단계: 컴포넌트 상태를 뜹니다(`captureSnapshot` · `captureSaveBody` · `captureSuspendedScene` 이 본문 쓰기 앞에서 한 번 부른다). 못 떴으면 오류를 남기고 false 입니다(찍기를 거절한다). 씬은 바꾸지 않습니다. */
        [[nodiscard]] bool beginStateCapture();
        /**
         * @brief `captureSnapshot` 이 같은 목적으로 쓴 봉투를 읽고(`GameStateSnapshot::readEnvelope`) 읽기 훅을 부릅니다. 성공하면 읽은 머리를 돌려줍니다.
         * @details 목적과 상관없이(세이브 · 핫 리로드) 교체 중에 졌으면 세이브 막기(`SaveGameSubsystem::notifySceneBroken`)를 걸고, 성공하면 푼다. 검증에서 진 것은 막기를 바꾸지 않는다(씬이 그대로다).
         *          세이브 목적에서 교체가 졌으면 그 씬을 디스크에서 다시 열고, 다시 서면 막기를 푼다.
         */
        [[nodiscard]] expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> readStateEnvelope( SerializePurpose purpose, const void* pInBuffer, uint32 size,
                                                                                                         unordered_map<uint64, uint64>* pOutMapObjectID = nullptr );
        /** @brief 복원이 끝난 뒤입니다(한 번에 · 나눠서 모두). 깨진 씬의 세이브 막기를 풀고 읽기 훅을 부릅니다. */
        void onStateRestored();
        /** @brief 복원이 진 뒤입니다. 교체 중에 졌으면 세이브 막기를 겁니다. */
        void onStateRestoreFailed( SerializePurpose purpose, SnapshotRestoreFailure failure );
        /** @brief 복원을 여러 프레임에 나눠 시작합니다(`IGameStateHost::beginRestore`). */
        void beginRestore( SerializePurpose purpose, const vector<uint8>& inBytes );
        /** @brief 시작한 복원을 잇습니다(`IGameStateHost::advanceRestore`). 끝나면 `restoreSnapshot` 과 같은 뒤처리를 합니다. */
        [[nodiscard]] StateRestoreProgress advanceRestore( const FrameTimeBudget& budget );

    private:
        /** @brief 지금 씬과 게임 상태를 세이브 목적으로 한 번 찍어 봉투 본문만 돌려줍니다(`captureSaveEnvelope` 가 칸 스택으로 감싼다). 세이브가 막혔거나 찍지 못하면 false 입니다. */
        [[nodiscard]] bool captureSaveBody( SaveBody& outBody );
        /** @brief 미니게임이 덮을 씬을 스냅숏과 세이브 본문으로 함께 찍습니다(`IGameStateHost::captureSuspendedScene`). 컴포넌트 상태는 한 번만 뜨고, 씬 오브젝트는 목적에 따라 달라지는 것만 두 번 쓴다. */
        [[nodiscard]] bool captureSuspendedScene( vector<uint8>& outSnapshot, SaveBody* pOutSaveBody );
        /** @brief `beginStateCapture` 가 뜬 상태로 미니게임 칸 스택 없는 @p purpose 봉투를 씁니다(세이브가 아닌 목적). @p pInOutListObject 는 `GameStateSnapshot::writeEnvelope` 과 같습니다. */
        [[nodiscard]] bool writeSnapshotEnvelope( SerializePurpose purpose, vector<uint8>& outBytes, vector<GameStateSnapshot::ObjectWrite>* pInOutListObject );
        /** @brief 활성 씬이 서버의 월드이면(클라이언트로 붙어 있거나 붙어 있던 씬) true 입니다. */
        [[nodiscard]] bool isInServerWorld() const;
        /** @brief 아래 층 서브시스템(세이브 슬롯 · 미니게임 흐름 · 리플레이 · 되감기 세계)에 넘기는 이 인스턴스의 상태 스냅샷 창구입니다. 인스턴스와 수명이 같다. */
        FUNCTION( TestCallable )
        IGameStateHost& getStateHost();
        /**
         * @brief Shipping/Gameplay: 현재 씬과 게임 상태를 인메모리 버퍼에 캡처합니다(체크포인트 · 타임 리와인드는 `Snapshot`, 세이브 파일은 `SaveGame`).
         * @details 같은 봉투(씬 오브젝트, 커스텀 상태, 컴포넌트 상태)를 두 목적이 함께 쓰므로 목적은 부르는 쪽이 정한다. 읽는 쪽(`restoreSnapshot`)도 같은 목적이어야 한다.
         *          봉투는 한 번 직렬화해 @p outBytes 에 담는다. C-ABI 의 `serializeState` 도 이 함수를 한 번 부른다.
         */
        FUNCTION( TestCallable )
        bool captureSnapshot( SerializePurpose purpose, vector<uint8>& outBytes );
        /**
         * @brief Shipping/Gameplay: `captureSnapshot` 과 같은 목적으로 찍은 버퍼로부터 씬과 게임 상태를 즉시 복원합니다.
         * @details 검증에서 진 버퍼는 씬을 건드리지 않는다. 교체 중에 졌으면(씬이 일부만 섰다) 세이브 막기를 걸고, 다음 성공한 복원이 푼다(`readStateEnvelope`).
         * @param pOutMapObjectID 있으면 성공 때 찍을 때 오브젝트 id → 지금 id 표를 담는다(`GameStateSnapshot::readEnvelope`).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool restoreSnapshot( SerializePurpose purpose, const vector<uint8>& inBytes, unordered_map<uint64, uint64>* pOutMapObjectID = nullptr );
        /** @brief 세이브 막기 문입니다 — 씬 전환 · 연출 · 깨진 복원이 범위형 막기를 들고, 들린 동안 세이브 목적 캡처가 거절된다. 게임 범위에도 걸려 있다. */
        FUNCTION( TestCallable )
        SaveBlockList& getSaveBlockList() { return _saveBlockList; }

    private:
        /** @brief `IGameStateHost` 를 이 인스턴스의 같은 이름 함수로 잇는 창구입니다(GameInstance.cpp). 기반을 하나로 두려고 멤버로 든다. */
        struct StateHostPort;

        /**
         * @brief `initialize` 의 단계를 차례로 돌립니다(게임 범위 걸기 → 팩 설정 적용 → 인스턴스 서브시스템 → 넷 세션 → 사운드 · 필수 데이터 → 자동 저장 → `onInitialize` → 게임 기능 → 모듈이 등록한 부분 → 첫 씬).
         * @details 멈춘 단계에서 바로 false 를 돌려주고, 거두기는 부르는 쪽(`initialize`)이 `shutdown` 한 번으로 한다 — 단계마다 되감기를 따로 적지 않는다.
         */
        [[nodiscard]] bool startInstance();
        /**
         * @brief 기동(`initialize`)이 쓰는 엔진 서비스가 있는지 아무것도 걸기 전에 확인합니다(언리얼 `InitializeDependency`). 들고 있지 않고 쓰는 자리에서 게임 창구로 찾는다.
         * @details 네트워크 세션은 모든 호스트의 필수 서비스다. UI · 사용자 설정은 Client 호스트 서브시스템라 창이 있는 호스트(클라이언트)에서는 필수이고,
         *          창이 없는 호스트(전용 서버 · 테스트)에서만 없다. 필수 서비스가 없으면 오류를 남기고 false 입니다(인스턴스가 서지 않는다).
         */
        [[nodiscard]] static bool validateEngineSubsystems( const GenericWindow* pWindow );
        /**
         * @brief `GameSettings` 의 다국어 · 입력 맵 칸을 적용합니다. 다국어 프로젝트를 못 읽은 것은 알리고 넘어갑니다(게임은 뜬다).
         * @return 입력 맵 묶음이 깨졌거나, 입력 맵을 적었는데 입력 서비스(`InputSubsystem`)가 없으면 false 입니다 — 조용히 건너뛰지 않는다.
         */
        [[nodiscard]] bool applyPackConfig();
        /** @brief gamesettings 의 사운드 이벤트 라이브러리(`_audioEvents`)를 올립니다. 적었는데 못 읽으면 오류를 남기고 false 입니다(적지 않았으면 true). */
        [[nodiscard]] bool loadAudioEvents();
        /**
         * @brief gamesettings 의 자동 저장 정책(`_autosaveSettings`)이 있으면 `AutosaveController` 를 세워 게임 범위에 겁니다. 적었는데 못 읽으면 오류를 남기고 false 입니다(적지 않았으면 true).
         * @details 저장 바이트는 세이브 슬롯과 같은 봉투다(`captureSnapshot` · `restoreSnapshot` 의 `SerializePurpose::SaveGame`). `update` 가 돌리고 `shutdown` 앞머리가 종료 저장을 맡긴다.
         */
        [[nodiscard]] bool startAutosave();
        /**
         * @brief gamesettings `gameFeatures` 의 게임 기능을 게임 범위 하나(`ScopedGameFeature`, 카탈로그는 팩 데이터 규칙)에 켭니다 — `onInitialize` 뒤 · 첫 씬 전의 필수 단계다.
         * @details 언리얼 Game Features 의 늘 켜진 기능 자리다. 미니게임(`MinigameSubsystem`)보다 먼저 켜 미니게임 범위의 해제 검사가 그 몫을 남은 것으로 세지 않게 하고,
         *          서브시스템 종료(미니게임 끄기) 뒤에 끈다. 비었으면 빈 범위다(기능 없는 게임도 같은 길).
         * @return 겹친 이름 · 등록되지 않은 기능 · 켜기가 진 기능이 있으면 알리고 false 입니다(게임 초기화 실패 — 필수 데이터 없이 띄우지 않는다).
         */
        [[nodiscard]] bool activateGameFeatures();
        /**
         * @brief gamesettings 가 `<RequiredData>` 로 적은 아이템(`items`) · 외형(`appearance`) 데이터를 읽어 게임 범위에 겁니다(외형은 아이템 뒤 — 아이템을 참조한다). 적지 않은 종류는 읽지 않는다.
         * @details 캐릭터 외형을 쓰는 게임마다 같은 로드 · 서비스 걸기 · 핫 리로드를 손으로 짜지 않게 데이터가 정한다(언리얼 GameInstance 서브시스템처럼 바탕이 세운다). 못 읽으면 false(게임을 띄우지 않는다).
         */
        [[nodiscard]] bool loadDeclaredCharacterData();
        /** @brief 게임 모듈이 이 인스턴스 범위에 등록한 부분마다 @p visit( TickableGameInstanceSubsystem& ) 를 부릅니다. 클라이언트 전용 부분이 먼저, 개발 전용 부분이 뒤다. 정의는 .cpp 에만 있다. */
        template <class TVisit>
        void visitTickableSubsystems( TVisit&& visit ) const;
        /** @brief `loadRequiredData` 의 경로를 만듭니다. 못 만들면 이유를 오류로 남기고 false 입니다. */
        [[nodiscard]] bool tryMakeRequiredDataPath( string_view typeLabel, string& outPath ) const;
        /** @brief 필수 데이터 @p assetID 를 읽지 못했음을 파일과 이유로 알립니다. */
        void reportRequiredDataFailure( string_view typeLabel, const AssetID& assetID ) const;
        /**
         * @brief 서버에 붙은 클라이언트이거나 활성 씬이 서버의 월드인 동안 세이브를 막습니다.
         * @details 클라이언트의 씬은 서버의 상태를 비춘 것이라 찍으면 남의 세계가 자기 진행이 된다(언리얼은 서버만 세이브한다). 세션이 닫혀도 그 씬을 떠날 때까지다. 호스트 · 혼자 하는 게임은 막지 않는다.
         */
        void updateNetSaveBlock();
        /** @brief 클라이언트 세션을 열기 직전입니다 — 혼자 하던 자리를 찍어 두고 자동 저장을 한 번 맡깁니다. 이미 서버의 월드에 있으면(다시 붙기 · 매치로 옮기기) 앞에 찍은 것을 둔다. */
        void onClientSessionOpening();
        /**
         * @brief 앱이 배경으로 가면(`AppSuspended`) 종료 때 쓰는 값을 지금 맡깁니다 — 종료 자동 저장 · 통계 · 이용 시간.
         * @details Android 는 배경의 프로세스를 `shutdown` 없이 죽인다(언리얼 `ApplicationWillEnterBackgroundDelegate` · 유니티 `OnApplicationPause` 자리). 쓰기는 저장소의 워커가 끝내고 여기서는 기다리지 않는다.
         */
        void onWindowLifecycle( WindowLifecycleEvent event );
        /** @brief 타이틀(없으면 입구) 씬을 요청합니다. 둘 다 열지 못하면 알립니다(서버의 월드라 저장은 막힌 채다). */
        void requestHomeScene() const;
        /** @brief 이 인스턴스의 게임 범위를 지금 범위 사슬에서 뗍니다(지금 범위면 앞 범위로 되돌리고, 테스트 범위(`ScopedGameScope`)가 이 범위를 상위로 이었으면 그 위를 잇게 한다). */
        void detachGameScope();
        /** @brief 게임 범위에 같은 타입이 이미 걸려 있음을 알립니다(`registerScopedSubsystem`). */
        void reportScopedSubsystemConflict( uint64 typeHash ) const;

    protected:
        GamePack       _gamePack; ///< 팩 루트와 gamesettings
        GenericWindow* _pWindow;  ///< 호스트 윈도우 (App 이 소유)

    private:
        GameStateSnapshot                 _stateSnapshot;        ///< 상태 스냅샷 봉투
        SaveBlockList                     _saveBlockList;        ///< 세이브 막기 문 — 게임 범위(씬 흐름이 빌린다)보다 먼저 서고 늦게 진다
        unique_ptr<StateHostPort>         _pStateHost;           ///< 서브시스템에 넘기는 상태 스냅샷 창구(`getStateHost`) — 그것을 빌리는 게임 범위보다 먼저 서고 늦게 진다
        Subscription                      _netClientSaveBlock;   ///< 서버의 월드에 있는 동안의 세이브 막기(`updateNetSaveBlock`)
        Subscription                      _clientSessionOpening; ///< 클라이언트 세션 열기 알림의 구독(`onClientSessionOpening`)
        Subscription                      _windowLifecycle;      ///< 주 창 수명 구독(`onWindowLifecycle`). 창이 없는 호스트는 비어 있다
        vector<uint8>                     _preSessionSave;       ///< 세션을 열기 전 자리(`SerializePurpose::SaveGame` 봉투). 비면 돌아갈 혼자 하던 자리가 없다
        SubsystemCollection               _gameScope;            ///< 게임 범위 — 인스턴스 서브시스템(화면 전환 · 로딩 화면)을 소유하고, 기동부터 종료까지 `GameInstanceSubsystem::findSubsystem<T>()` 의 지금 범위다
        SharedAssetRef<ItemCatalog>       _pItemCatalog;         ///< `<RequiredData type="items">` 를 적은 게임의 아이템 카탈로그(공유 캐시의 한 벌, 게임 범위 서비스)
        unique_ptr<AppearanceDatabase>    _pAppearanceDatabase;  ///< `<RequiredData type="appearance">` 를 적은 게임의 외형 데이터(게임 범위 서비스)
        unique_ptr<AppearanceDataWatcher> _pAppearanceWatcher;   ///< 외형 데이터 핫 리로드(`update` 가 돌린다). 감시 창구가 없으면 비었다
        unique_ptr<AutosaveController>    _pAutosave;            ///< `autosaveSettings` 를 적은 게임의 자동 저장(게임 범위 서비스)
        unique_ptr<ScopedGameFeature>     _pGameFeatureScope;    ///< gamesettings `gameFeatures` 의 게임 범위 기능(`activateGameFeatures` 가 켜고 서브시스템 종료 뒤에 끈다)
        string                            _loadedAudioEvents;    ///< `loadAudioEvents` 가 올린 사운드 이벤트 파일 — `shutdown` 이 내린다(비면 올린 것 없음)
        vector<shared_ptr<const void>>    _listBoundCatalog;     ///< 범위의 칸에 건 카탈로그의 판들(`followScopedSubsystem` — 인스턴스와 함께 놓는다. 다시 읽기는 개발 구성에만 있다)
        vector<Delegate<void()>>          _listFollowedService;  ///< 다시 읽힌 카탈로그를 범위의 칸에 다시 거는 일(`followScopedSubsystem`)
        uint8                             _bStarted        : 1;  ///< `initialize` 가 끝까지 섰다 — 종료 저장 · 세션 명령은 이때만
        uint8                             _bDerivedEntered : 1;  ///< `onInitialize` 에 들어갔다 — `onShutdown` 은 이때만(파생은 자기 부분 실패를 스스로 거둔다)
        uint8                             _bInputMapLoaded : 1;  ///< 엔진의 통합 입력 맵에 이 인스턴스의 묶음을 실었다 — 종료가 비운다(다음 게임 · 하네스가 앞 게임의 바인딩을 들고 돌지 않는다)
        uint8                             _bSecuritySet    : 1;  ///< 넷 세션에 이 인스턴스의 보안 제공자를 넣었다 — 거둘 때 이 인스턴스가 넣은 것만 뺀다
    };
} // namespace sw
