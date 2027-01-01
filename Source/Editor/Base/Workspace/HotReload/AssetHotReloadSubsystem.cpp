#include "pch.h"

#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/Stopwatch.h"

#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"
#include "Dev/Tools/Material/MaterialGraphCooker.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/Asset/EditorAssetImportJob.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetReferenceTracker.h"
#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct AssetHotReloadSubsystemInternal
        {
            /** @brief 파일 감시가 콘텐츠 루트 기준으로 만든 경로를 캐시 · 로더에 넘길 에셋 id 로 바꾸는 한 곳입니다(디스크 → id 경계). */
            [[nodiscard]] static AssetID toAssetID( string_view relativePath ) { return AssetID{ relativePath }; }

            /**
             * @brief `GraphRefresh` 의 워커 본문입니다. 콘텐츠 트리를 훑고 모든 그래프를 컴파일해 생성물을 맞춥니다. 돌려주는 값은 모두 맞췄는지다(까닭은 컴파일 · 쓰기가 오류로 남긴다).
             * @details 종료가 시작됐으면 쓰지 않고 빈 값이다 — 갱신이 대기로 남아 다음 인스턴스가 그 파일을 다시 처리한다.
             */
            [[nodiscard]] static optional<bool> refreshGraphs( const AssetPaths* const& pAssetPaths, const StopToken& stopToken )
            {
                const MaterialGraphSourceList sources = MaterialGraphCooker::collectSources( pAssetPaths->getRootFolderPath() );
                if ( stopToken.isStopRequested() )
                    return nullopt;
                return MaterialGraphCooker::cookSources( *pAssetPaths, sources, WriteMode::Apply, nullptr );
            }

            /** @brief 임포트 대기열의 차례이자 같은 원본의 기준입니다. 대소문자만 다른 경로는 같은 원본이다. */
            [[nodiscard]] static bool isImportPathBefore( const EditorAssetImportItem& lhs, const EditorAssetImportItem& rhs )
            {
                return StringUtil::compare( lhs._relativePath, rhs._relativePath, TextCase::IgnoreCase ) < 0;
            }

            /** @brief 감시 울타리 표지 파일 이름입니다(작업 도메인 폴더 바로 아래 — 이 프로세스의 실행 뿌리 안이라 다른 에디터와 겹치지 않는다). */
            static constexpr const utf8* kFenceFileName = "contentfence.tmp";
            /** @brief 표지 사건을 기다리는 시한입니다. 감시는 보통 몇 ms 안에 알린다. */
            static constexpr Duration kFenceTimeout = Duration::fromSeconds( 5 );
            /**
             * @brief 울타리를 한 번 돌릴 때 기다린 시간으로 세는 상한입니다.
             * @details 표지 사건은 프레임 끝의 감시 갱신이 모으고 훑고 나눠 줘야 온다(갱신 세 번). 벽시계로 재면 씬을 바꾸는 몇 초짜리 프레임 하나가 시한을 다 써, 감시가 돌 기회 없이 포기했다.
             */
            static constexpr Duration kFenceMaxPollStep = Duration::fromMilliseconds( 100 );
            /** @brief 표지 사건 뒤에 사본이 일으킨 임포트가 끝나기를 기다리는 시한입니다. 텍스처 압축은 큰 이미지 하나에 수십 초 걸릴 수 있다. */
            static constexpr Duration kFenceImportTimeout = Duration::fromSeconds( 120 );

            /** @brief 맡김 칸(`IModuleStateTable`)에 둘 바뀐 파일 목록의 키와 형식 판입니다. */
            static constexpr string_view kPendingStoreKey = "editor.assetHotReload.pending";
            static constexpr FormatDesc  kPendingFormat{ "EDHR" };

            /** @brief 감시 값 `Editor.AssetImportBusy` — 원본 임포트가 돌거나 기다리면 1 입니다(감시 값은 에디터 없는 호스트에도 등록돼 조회가 nullptr 일 수 있다). 시나리오가 임포트가 끝나기를 기다린다. */
            [[nodiscard]] static bool tryGetImportBusy( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
                outValue                                  = pHotReload != nullptr && pHotReload->isImportBusy() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.AssetCascadeReloadCount` — 연쇄로 다시 읽은 에셋의 누적 수입니다(부모를 고친 뒤 자식이 다시 읽혔는지 시나리오가 기다린다). */
            [[nodiscard]] static bool tryGetCascadeReloadCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
                outValue                                  = pHotReload != nullptr ? static_cast<float64>( pHotReload->getCascadeReloadCount() ) : 0.0;
                return true;
            }

            /** @brief `Editor.AssetImportBusy` 의 활동 수 — 끝난 원본 임포트의 누적 수입니다. 기다리는 원본이 여럿이면 하나씩 끝날 때마다 오른다. */
            [[nodiscard]] static uint64 getImportActivity( const GameObjectManager* /*pManager*/ )
            {
                const AssetHotReloadSubsystem* pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
                return pHotReload != nullptr ? pHotReload->getFinishedImportCount() : 0u;
            }

            /** @brief 감시 값 `Editor.AssetImportFinishedCount` — 끝난 원본 임포트의 누적 수입니다(`WaitUntil` 이 임포트가 시작돼 끝난 것을 알아본다). */
            [[nodiscard]] static bool tryGetImportFinishedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
                outValue                                  = pHotReload != nullptr ? static_cast<float64>( pHotReload->getFinishedImportCount() ) : 0.0;
                return true;
            }

            /**
             * @brief 디스크 경로 @p diskPath 의 에셋 id 를 디스크 표기(대소문자 그대로, `/` 구분)로 돌려줍니다 — 감시 사건과 저장이 같은 규칙으로 쓴다. 트리 밖이면 빈 글입니다.
             * @details 콘텐츠 루트(임포트 원본도 그 아래다) · 작업 도메인을 한 규칙(`AssetPaths::toContentAssetID`, 짝은 `joinContentPath`)으로 푼다.
             */
            static string makeTreePath( string_view diskPath ) { return AssetPaths::toContentAssetID( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), diskPath ); }

            /** @brief 감시 사건의 트리 표기(`makeTreePath`)입니다. 사건의 `_folder` 는 감시 루트(콘텐츠 루트 · 작업 도메인 폴더)이고 `_filename` 은 그 아래 상대 경로다(`FileWatcher::pushChange`). */
            static string makeEventPath( const FileChangeEvent& changeEvent ) { return makeTreePath( changeEvent.makePath().str() ); }

            /** @brief 울타리 표지 파일의 절대 경로입니다. */
            static AbsolutePath makeFenceMarkerPath() { return AssetPaths::getScratchFolderPath().join( kFenceFileName ); }

            /**
             * @brief 감시 사건이 울타리 표지 파일의 것이면 true 입니다 — 바뀐 파일로 세지 않는다(에셋이 아니다).
             * @details 이름만 견주면 다른 폴더의 같은 이름이 맞는다 — 전체 경로로 견준다(디스크 경로라 OS 규칙, 접은 키는 리눅스에서 대소문자만 다른 폴더를 같게 본다).
             */
            static bool isFenceMarkerEvent( const FileChangeEvent& changeEvent )
            {
                const string_view leafName = PathUtil::getFileNamePart( changeEvent._filename );
                return leafName == kFenceFileName && changeEvent.makePath().isSamePath( makeFenceMarkerPath() );
            }

            /** @brief 시작 차단 조건 — 시나리오 사본 폴더를 새로 만든 뒤 파일 감시가 그 쓰기를 알릴 때까지 진행 중입니다. 에디터가 없으면 해당 없음입니다. */
            static AutomationReadiness getFenceReadiness()
            {
                AssetHotReloadSubsystem* pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>(); // 에디터 범위가 없으면 nullptr — 막지 않는다
                if ( pHotReload == nullptr )
                    return AutomationReadiness::notApplicable();
                return pHotReload->pollContentWatchFence() ? AutomationReadiness::waiting( 0, "the file watch has not reported the scratch copy yet" ) : AutomationReadiness::ready();
            }

            /**
             * @brief 실제로 감시할 확장자 목록을 정합니다.
             * @details `EditorToolDefaults.json` 의 `_listHotReloadExtension` 이 정책이고, 다시 읽을 캐시가 있는 종류(`EditorAssetTypeRegistry`)가 한계입니다.
             *          설정이 비어 있으면 그 종류 전부를 봅니다. 설정에 처리할 수 없는 확장자가 있으면 경고하고 뺍니다.
             */
            static vector<string> resolveWatchExtensions()
            {
                // 반환 객체는 하나다 — 두 지역 변수를 각각 return 하면 NRVO 가 빠진다(`-Wnrvo`).
                vector<string>        listExtension{};
                const vector<string>& listConfigured = editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._listHotReloadExtension;
                if ( listConfigured.empty() )
                {
                    EditorAssetTypeRegistry::appendReloadableSuffixes( listExtension );
                    return listExtension;
                }

                vector<string> listHandled{};
                EditorAssetTypeRegistry::appendReloadableSuffixes( listHandled );
                listExtension.reserve( listConfigured.size() );
                for ( const string& extension : listConfigured )
                {
                    if ( ContainerUtil::containsIf( listHandled, [&extension]( const string& handled )
                    { return StringUtil::equals( handled, extension, TextCase::IgnoreCase ); } ) )
                    {
                        listExtension.push_back( extension );
                        continue;
                    }
                    SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.IgnoringHotReloadExtension", "Ignoring hot-reload extension '%#' because it has no handler (EditorToolDefaults.json)", extension.c_str() );
                }
                return listExtension;
            }

            /**
             * @brief @p cacheRegistry 에서 그 경로를 가진 캐시(`AssetCacheBase::isCached`)마다 `reload` 를 호출합니다. 이름을 모르는 모듈 캐시를 처리하는 경로입니다.
             * @return 하나라도 실패하면 Failed, 하나라도 다시 읽었으면 Reloaded, 그 경로를 든 캐시가 없으면 NotTracked 입니다.
             */
            static ReloadResult reloadInCachesHolding( const AssetManager::CacheRegistry& cacheRegistry, const AssetID& assetID )
            {
                const string_view relativePath = assetID.view();
                bool              bReloaded{ false };
                bool              bFailed{ false };
                for ( AssetCacheBase* pCache : cacheRegistry.getAllAssetCache() )
                {
                    const AssetCacheReloadFunction pReload = cacheRegistry.findReloadFunction( pCache );
                    if ( pReload == nullptr || pCache->isCached( relativePath ) == false )
                        continue;
                    SW_LOG_INFO_ID( "AssetHotReloadSubsystem.HotReloadingAsset2", "Hot-Reloading asset: %# (%#)", relativePath, pCache->getAssetTypeName() );
                    const ReloadResult result = pReload( *pCache, assetID );
                    bReloaded                 = bReloaded || result == ReloadResult::Reloaded;
                    bFailed                   = bFailed || result == ReloadResult::Failed;
                }
                if ( bFailed )
                    return ReloadResult::Failed;
                return bReloaded ? ReloadResult::Reloaded : ReloadResult::NotTracked;
            }

            /**
             * @brief `reloadCaches` 의 본문 — 캐시를 다시 읽기만 하고 적지 않습니다. 결과를 집계(`HotReloadTrackerSubsystem`)에 적는 곳은 `reloadCaches` 한 곳이다.
             * @param outReason 실패면 까닭 한 줄(정적 글)을 받습니다.
             */
            static ReloadResult reloadCacheEntries( const AssetReloadRoute& route, const AssetID& assetID, const utf8*& outReason )
            {
                const string_view relativePath = assetID.view();
                if ( route._pCacheTypeName == nullptr )
                    return ReloadResult::NotTracked;

                // 에디터는 `EngineSubsystems.h` 를 볼 수 없다(모듈 경계). 호스트가 넘겨준 서비스를 쓴다. 에셋 관리자가 없는 실행(헤드리스 도구)은 가진 캐시가 없다.
                AssetManager* pAssetManager = EditorSubsystem::findSubsystem<AssetManager>();
                if ( pAssetManager == nullptr )
                    return ReloadResult::NotTracked;
                const AssetManager::CacheRegistry& cacheRegistry      = pAssetManager->getCacheRegistry();
                const utf8* const                  kCacheFailedReason = "the asset cache could not read the file - the previous version runs";
                if ( route._pCacheTypeName[0] == '\0' )
                {
                    // 모듈이 로드한 캐시 — 이름 대신 그 경로를 가진 캐시가 다시 읽는다. 아무도 읽지 않은 파일이면 할 일이 없다(다음에 읽는 쪽이 새 내용을 읽는다).
                    const ReloadResult result = reloadInCachesHolding( cacheRegistry, assetID );
                    if ( result == ReloadResult::Failed )
                        outReason = kCacheFailedReason;
                    return result;
                }
                AssetCacheBase* pCache = cacheRegistry.findAssetCache( route._pCacheTypeName );
                if ( pCache == nullptr )
                {
                    SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.HotReloadNoAsset", "Hot reload: no asset cache '%#' is registered for %#", route._pCacheTypeName, relativePath );
                    outReason = "no asset cache is registered for its type";
                    return ReloadResult::Failed;
                }
                const AssetCacheReloadFunction pReload = cacheRegistry.findReloadFunction( pCache );
                if ( pReload == nullptr )
                {
                    SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.HotReloadAssetCache", "Hot reload: asset cache '%#' has no reload function (registered without AssetCacheRegistrationUtil::getReloadFunction) - %# is not reloaded", route._pCacheTypeName, relativePath );
                    outReason = "its asset cache has no reload function";
                    return ReloadResult::Failed;
                }
                SW_LOG_INFO_ID( "AssetHotReloadSubsystem.HotReloadingAsset", "Hot-Reloading asset: %#", relativePath );
                const ReloadResult result = pReload( *pCache, assetID );
                if ( result == ReloadResult::Failed )
                {
                    outReason = kCacheFailedReason;
                    return ReloadResult::Failed;
                }
                // 이름으로 맡은 캐시가 그 파일을 들고 있지 않거나 디바이스가 없어도(NotTracked) 예전처럼 사용자에게 알린다 — 다음에 읽는 쪽이 새 내용을 읽는다.
                return ReloadResult::Reloaded;
            }

            /**
             * @brief @p objects 에서 그 에셋을 쓰는 컴포넌트를 찾아, 인스펙터에서 그 프로퍼티를 고쳤을 때처럼 `onPropertyChanged` 를 호출합니다. 언리얼의 PostEditChange 에 해당합니다.
             * @details 찾는 기준은 리플렉션이다. 값이 그 경로인 에셋 경로 프로퍼티(`AssetRef<T>` · `DataPath`)를 찾는다.
             *          컴포넌트에는 리로드 전용 코드가 필요 없다. 에셋에서 계산한 상태는 `onPropertyChanged` 가 값이 같아도 다시 맞춰야 한다.
             * @return `onPropertyChanged` 를 호출한 프로퍼티 수입니다.
             */
            static uint32 notifyAssetUsers( GameObjectManager& objects, string_view relativePath )
            {
                uint32 notified = 0;
                objects.forEachGameObject( DevSceneIterationAccess::getKey(), [relativePath, &notified]( GameObject* pObject )
                {
                    for ( Component* pComponent : pObject->getComponents() )
                    {
                        if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                            continue;
                        ComponentAssetPathUtil::forEachAssetPath( *pComponent, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [pComponent, relativePath, &notified]( const ComponentAssetPathUtil::Value& value )
                        {
                            const string_view path = value.getPath();
                            if ( path.empty() || PathUtil::isSameAssetID( path, relativePath ) == false )
                                return;
                            pComponent->onPropertyChanged( value._pTopProperty->getPropertyName() ); // 중첩 구조체 안의 경로면 그것을 품은 맨 위 칸으로 알린다
                            ++notified;
                        } ) );
                    }
                } );
                return notified;
            }
        };
    } // namespace

    // 입력 형식은 헤더가 잡 멤버(`IdentityReader::_pJob`)의 형식 인자로 앞 선언하므로 익명 이름공간 밖에 둔다(입력의 칸 형식도 함께).

    /** @brief 정체성 읽기 하나입니다 — 디스크 자리와 에셋 id(자리는 에디터 스레드가 지었다). */
    struct AssetIdentityRead
    {
        AbsolutePath _absPath;
        string       _assetID;
    };

    /**
     * @brief 정체성 읽기 잡의 입력입니다. 규칙은 잡이 함께 들어 에디터가 먼저 내려가도 유효하다.
     * @details 바뀐 파일의 정체성(`.meta`)을 워커에서 읽는다. 에디터 스레드는 결과를 런타임 GUID 색인에 넣기만 한다(`AssetHotReloadSubsystem::IdentityReader::poll`).
     */
    struct AssetIdentityReadInput
    {
        shared_ptr<const AssetIdentityRules> _pRules;
        vector<AssetIdentityRead>            _listRead;

        /** @brief 읽기 본문입니다(아무 스레드). */
        static void readAll( const AssetIdentityReadInput& input, vector<AssetIndexEntry>& outListRecord )
        {
            for ( const AssetIdentityRead& read : input._listRead )
            {
                if ( FileUtil::isRegularFile( read._absPath ) == false )
                    continue;
                const optional<AssetGUID> guid = input._pRules->readIdentity( read._absPath, read._assetID );
                if ( guid.has_value() )
                    outListRecord.push_back( AssetIndexEntry{ *guid, read._assetID } );
            }
        }

        /** @brief 워커 본문(`EditorBackgroundJob::start`)입니다. 종료 신호를 보지 않고 늘 싣는다. */
        static optional<vector<AssetIndexEntry>> runReadJob( const AssetIdentityReadInput& input, const StopToken& /*stopToken*/ )
        {
            optional<vector<AssetIndexEntry>> listRecord{ vector<AssetIndexEntry>{} }; // 반환 형식 그대로의 지역이라 NRVO 가 된다
            readAll( input, *listRecord );
            return listRecord;
        }
    };

    AssetHotReloadSubsystem::AssetHotReloadSubsystem()
        : _pReferenceTracker{ make_unique<AssetReferenceTracker>() }
        , _mapAppliedContentHash{}
        , _keyScratch{}
        , _cascadeReloadCount{ 0 }
        , _importQueue{}
        , _listDeferredFile{}
        , _listPendingCascade{}
        , _overwriteQuestions{}
        , _changedPaths{}
        , _identityReader{}
        , _graphRefresh{}
        , _contentWatchFence{}
        , _assetWatch{}
        , _contentWatch{}
        , _scratchAssetWatch{}
        , _scratchContentWatch{}
    {
    }

    AssetHotReloadSubsystem::~AssetHotReloadSubsystem()
    {
        shutdown();
    }

    bool AssetHotReloadSubsystem::initialize()
    {
        shutdown();
        // 죽은 에디터 · 도구가 끝내지 못한 여러 파일 연산(옮기기 · 산출물 교체)을 감시 · 색인보다 먼저 되돌린다 — 색인이 반쯤 옮긴 트리를 읽지 않게.
        EditorFileTransaction::recoverAbandoned();

        const vector<string> listExtension = AssetHotReloadSubsystemInternal::resolveWatchExtensions();
        if ( listExtension.empty() )
        {
            SW_LOG_INFO_ID( "AssetHotReloadSubsystem.AssetHotReloadNo", "Asset hot reload: no extensions to watch, not enabling it." );
            return false;
        }

        _identityReader.loadRules();

        FileChangeWatcher&       fileWatch = EditorSubsystem::getSubsystem<FileChangeWatcher>(); // 필수 — 에디터가 서는 호스트는 늘 개발 계층(`DevToolsModule`)을 세운다. 없으면 호스트 결함이라 멈춘다
        const FileChangeDelegate fileWatchDelegate{ SW_DELEGATE_METHOD( FileChangeDelegate, &AssetHotReloadSubsystem::onAssetFileChanged, this ) };
        const FileChangeDelegate treeWatchDelegate{ SW_DELEGATE_METHOD( FileChangeDelegate, &AssetHotReloadSubsystem::onAssetTreeChanged, this ) };
        const AbsolutePath&      rootFolder = editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath();
        // 임포트 원본(도메인 폴더의 `raw/`)도 이 아래다. 원본은 언리얼 Auto Reimport 처럼 다시 임포트하고, 그 산출물의 변경은 같은 감시가 다시 알린다.
        _assetWatch = fileWatch.watch( rootFolder, ScanDepth::Recursive, listExtension, fileWatchDelegate );
        if ( _assetWatch.isActive() == false )
            return false; // 감시 창구가 이유를 남겼다
        // 디스크 목록을 가진 화면(콘텐츠 브라우저)이 다시 읽을 때를 알도록, 종류와 무관하게 모든 변경을 센다.
        _contentWatch = fileWatch.watch( rootFolder, ScanDepth::Recursive, {}, treeWatchDelegate );
        // 작업 도메인(시나리오 사본 · 가져오기 · 미리보기)은 콘텐츠 루트 밖, 실행 뿌리 아래라 따로 건다. 못 걸면 작업 도메인의 바깥 변경만 다시 읽지 않는다.
        const AbsolutePath& scratchFolder = AssetPaths::getScratchFolderPath();
        if ( FileUtil::ensureFolderExists( scratchFolder ).has_value() )
        {
            _scratchAssetWatch   = fileWatch.watch( scratchFolder, ScanDepth::Recursive, listExtension, fileWatchDelegate );
            _scratchContentWatch = fileWatch.watch( scratchFolder, ScanDepth::Recursive, {}, treeWatchDelegate );
        }
        // 선택 조회(②): 맡김 칸이 없는 호스트(테스트 · 도구)는 이어받을 것이 없다.
        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        if ( pStore != nullptr )
        {
            vector<string> listPendingPath;
            takePendingPaths( *pStore, listPendingPath );
            for ( string& pendingPath : listPendingPath )
            {
                routeChangedFile( std::move( pendingPath ) );
            }
        }
        return _assetWatch.isActive();
    }

    void AssetHotReloadSubsystem::storePendingPaths( IModuleStateTable& store, const vector<string>& listPath )
    {
        if ( listPath.empty() )
            return;
        Archive archive;
        archive.writeFormatHeader( AssetHotReloadSubsystemInternal::kPendingFormat );
        editor::UndoStep::writeUndoArgument( archive, listPath );
        store.store( AssetHotReloadSubsystemInternal::kPendingStoreKey, archive.releaseBytes() );
    }

    void AssetHotReloadSubsystem::takePendingPaths( IModuleStateTable& store, vector<string>& outListPath )
    {
        outListPath.clear();
        vector<uint8> bytes;
        if ( store.take( AssetHotReloadSubsystemInternal::kPendingStoreKey, bytes ) == false )
            return;
        Archive archive( bytes.data(), bytes.size() );
        if ( archive.validateFormatHeader( AssetHotReloadSubsystemInternal::kPendingFormat ).has_value() == false || editor::UndoStep::readUndoArgument( archive, outListPath ) == false )
        {
            outListPath.clear();
            SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.PendingPathsUnreadable", "The changed files the previous editor instance left could not be read - they are handled when they change again" );
        }
    }

    void AssetHotReloadSubsystem::shutdown()
    {
        // 끝내지 못한 것을 먼저 적는다 — 아래 취소가 도는 원본의 나머지를 건너뛴다(끝난 원본을 다시 올려도 내용 해시가 같아 할 일이 없다).
        // 대기 원본은 파일 수만큼 늘 수 있다(대량 변경 뒤). 선형 검사로 하면 종료가 N^2 이므로 집합으로 한 번씩만 센다.
        vector<string>        listPendingPath;
        unordered_set<string> uniquePendingPath;
        const auto            addPending = [&]( const string& relativePath )
        {
            if ( uniquePendingPath.insert( relativePath ).second )
                listPendingPath.push_back( relativePath );
        };
        vector<string> listImportPath;
        _importQueue.appendPaths( listImportPath );
        for ( const string& importPath : listImportPath )
        {
            addPending( importPath );
        }
        for ( const string& deferredPath : _listDeferredFile )
        {
            addPending( deferredPath );
        }
        for ( const string& cascadePath : _listPendingCascade )
        {
            addPending( cascadePath );
        }
        if ( _graphRefresh.isPending() && _graphRefresh.getChangedPath().empty() == false )
            addPending( _graphRefresh.getChangedPath() ); // 다음 인스턴스가 그 파일을 다시 처리해 생성물을 맞춘다
        appendQuestionPaths( _overwriteQuestions.takeAll(), listPendingPath );
        IModuleStateTable* const pStore = listPendingPath.empty() ? nullptr : editor::EditorSubsystem::findSubsystem<IModuleStateTable>(); // 종료 경로라 이미 없을 수 있다
        if ( pStore != nullptr )
            storePendingPaths( *pStore, listPendingPath );

        _importQueue.shutdown();
        _identityReader.poll( true );
        _listDeferredFile.clear();
        _listPendingCascade.clear();

        _assetWatch.reset();
        _contentWatch.reset();
        _scratchAssetWatch.reset();
        _scratchContentWatch.reset();
    }

    void AssetHotReloadSubsystem::update()
    {
        // 감시 사건은 프레임 끝에 온다(`FileChangeWatcher::update` — 개발 도구가 한 번 돌린다).
        pollImportJob();
        _identityReader.poll( false );
        _graphRefresh.poll();
        // 감시 사건이 올린 변경 번호를 다음 갱신에서 색인에 반영한다(바뀐 파일만 다시 읽거나 전체 스캔).
        _pReferenceTracker->update( _changedPaths.getSerial(), *this );
        if ( _listPendingCascade.empty() || _pReferenceTracker->getIndex().isReady() == false )
            return;
        // 처리 차례는 결과와 무관하다 — 파일은 모두 디스크에 있고, 서로 의존하는 것은 `reloadDependents` 가 의존 차례로 다시 읽는다.
        vector<string> listPath = std::move( _listPendingCascade );
        _listPendingCascade.clear();
        VectorUtil::sortUnique( listPath );
        for ( const string& relativePath : listPath )
        {
            reloadDependents( relativePath );
        }
    }

    const EditorAssetIndex& AssetHotReloadSubsystem::getReferenceIndex() const
    {
        return _pReferenceTracker->getIndex();
    }

    bool AssetHotReloadSubsystem::isReferenceIndexCurrent() const
    {
        return _pReferenceTracker->isCurrent( _changedPaths.getSerial() );
    }

    EditorAssetIndex* AssetHotReloadSubsystem::findCurrentReferenceIndex()
    {
        return _pReferenceTracker->findCurrentIndex( _changedPaths.getSerial() );
    }

    void AssetHotReloadSubsystem::restartPendingReferenceScan()
    {
        _pReferenceTracker->restartPendingScan( _changedPaths.getSerial(), *this );
    }

    bool AssetHotReloadSubsystem::isReferenceScanPending() const
    {
        return _pReferenceTracker->isScanPending();
    }

    void AssetHotReloadSubsystem::onAssetTreeChanged( const vector<FileChangeEvent>& listEvent )
    {
        for ( const FileChangeEvent& changeEvent : listEvent )
        {
            const string treePath = AssetHotReloadSubsystemInternal::makeEventPath( changeEvent );
            if ( treePath.empty() )
                continue; // 트리 밖 — 콘텐츠 루트 안의 옛 작업 도메인 자리(`scratch/` 폴더)에 남은 찌꺼기다
            _changedPaths.recordEvent();
            if ( AssetHotReloadSubsystemInternal::isFenceMarkerEvent( changeEvent ) )
            {
                _contentWatchFence.markSeen(); // 울타리 표지 — 바뀐 파일로 세지 않는다
                continue;
            }
            // 확장자가 없는 이름은 폴더로 본다. 폴더가 생기거나 사라지거나 옮겨지면 감시 창구가 안의 파일을 하나씩 알리므로 폴더 사건은 버린다.
            if ( PathUtil::getExtension( changeEvent._filename ).empty() )
                continue;
            const string assetID = PathUtil::normalizePath( treePath ).str();
            if ( changeEvent._action != FileWatcherAction::Removed && changeEvent._action != FileWatcherAction::RenamedOldName )
                _identityReader.queue( assetID );
            _changedPaths.add( assetID );
        }
    }

    bool AssetHotReloadSubsystem::pollContentChange( const DiskPath& diskPath, uint64 serial, uint64& inoutSeenSerial, uint64& inoutHash )
    {
        if ( serial == inoutSeenSerial )
            return false; // 감시가 아무 변경도 알리지 않았다
        const expected<uint64> hash = ContentHash::computeFile( diskPath );
        if ( hash.has_value() == false )
            return false; // 쓰는 중이라 못 읽었다. 번호를 남겨 두어야 다음 틱이 다시 본다
        inoutSeenSerial = serial;
        if ( *hash == inoutHash )
            return false;
        inoutHash = *hash;
        return true;
    }

    bool AssetHotReloadSubsystem::updateContentHash( const DiskPath& diskPath, uint64& inoutHash )
    {
        const expected<uint64> hash = ContentHash::computeFile( diskPath );
        if ( hash.has_value() == false || *hash == inoutHash ) // 읽지 못하면(쓰는 중) 다음 틱에 다시 본다
            return false;
        inoutHash = *hash;
        return true;
    }

    bool AssetHotReloadSubsystem::takeChangedPaths( vector<string>& outListPath )
    {
        return _changedPaths.take( outListPath );
    }

    void AssetHotReloadSubsystem::discardChangedPaths()
    {
        _changedPaths.discard();
    }

    bool AssetHotReloadSubsystem::pollContentWatchFence()
    {
        if ( _scratchContentWatch.isActive() == false )
            return false; // 사본(작업 도메인)을 보는 감시가 없다 — 기다릴 사건이 오지 않는다
        return _contentWatchFence.poll( isImportBusy() );
    }

    void AssetHotReloadSubsystem::onAssetFileChanged( const vector<FileChangeEvent>& listEvent )
    {
        for ( const FileChangeEvent& changeEvent : listEvent )
        {
            // 저장은 원자적이다(임시 파일 → 이름 바꿔 끼우기, `FileUtil::writeFile`) — 그 저장은 Modified 가 아니라 새 이름(RenamedNewName)으로 온다.
            // 바깥 편집기의 "안전한 저장" 도 같다. 새로 생긴 파일(Added)은 아직 가진 캐시가 없어 할 일이 없지만 검증은 돈다.
            const bool bContentChanged = changeEvent._action == FileWatcherAction::Modified || changeEvent._action == FileWatcherAction::RenamedNewName ||
                                         changeEvent._action == FileWatcherAction::Added;
            if ( bContentChanged == false )
                continue;
            string relPath = AssetHotReloadSubsystemInternal::makeEventPath( changeEvent ); // 트리 밖(옛 작업 도메인 자리)이면 빈 글
            if ( relPath.empty() == false )
                routeChangedFile( std::move( relPath ) );
        }
    }

    void AssetHotReloadSubsystem::routeChangedFile( string relativePath )
    {
        // 워커 임포터의 원본(모델 · 텍스처 · 높이장 원본)은 임포트 잡이 임포트한다 — 에디터 스레드에서 동기로 돌지 않는다.
        const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( relativePath );
        if ( route._pfnImportBatch != nullptr )
        {
            requestSourceImport( relativePath, route._pfnImportBatch );
            return;
        }

        // 임포트가 도는 동안 그 밖의 파일은 미룬다 — 임포트 결과는 여러 파일이라, 쓰는 도중에 읽으면 반쯤 쓴 DDS 나 옆 폴더가 비어 있는 메시를 읽는다.
        if ( isImportBusy() )
        {
            _listDeferredFile.push_back( std::move( relativePath ) );
            return;
        }
        handleChangedFile( relativePath );
    }

    void AssetHotReloadSubsystem::handleChangedFile( const string& relativePath )
    {
        // 에디터가 저장하며 이미 반영했으면(`applySavedAsset`) 같은 저장의 늦은 사건이다
        if ( isAlreadyApplied( relativePath ) )
            return;
        // 저장 뒤 바깥에서 또 바뀌었다. 기억을 지워 다음 같은 내용도 반영한다
        PathUtil::normalizePathInto( relativePath, _keyScratch );
        _mapAppliedContentHash.erase( _keyScratch );
        applyChangedFile( relativePath );
    }

    void AssetHotReloadSubsystem::applyChangedFile( const string& relativePath )
    {
        // 놓인 채 남은 항목은 먼저 비운다 — 아무도 안 쓰는 파일을 다시 읽지 않고, 다음 요청이 새 파일을 읽는다.
        if ( AssetManager* const pAssetManager = EditorSubsystem::findSubsystem<AssetManager>() )
            (void)pAssetManager->getCacheRegistry().collectUnusedAssets( 0 );
        // 사건을 꺼낸 때 파일이 이미 없으면(이름을 바꾸고 지운 사본 폴더의 늦은 "바뀜" 사건) 다시 읽을 내용이 없다 — 지운 사건이다.
        // 캐시의 다시 읽기는 파일을 디스크에서 읽어 `File.NotFound` 를 남겼다(시나리오 `asset_manage` 다음 단계에서 났다). 캐시가 든 파일만 디스크에 묻는다(묶음 수천 개에 stat 수천 번을 하지 않는다).
        const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( relativePath );
        const bool             bHeld = isHeldInCaches( route, AssetHotReloadSubsystemInternal::toAssetID( relativePath ) );
        if ( bHeld && FileUtil::exists( AssetPaths::joinContentPath( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), relativePath ) ) == false )
        {
            SW_LOG_INFO_ID( "AssetHotReloadSubsystem.ChangedFileGone", "Hot reload skipped %# - the file was removed before its change was handled", relativePath.c_str() );
            return;
        }
        // 대상이 아닌 파일은 NotTracked, 등록되지 않은 캐시는 Failed(오류를 남겼다) — 어느 쪽이든 감시는 이어 간다.
        if ( reloadChangedAsset( AssetHotReloadSubsystemInternal::toAssetID( relativePath ) ) == ReloadResult::Failed )
            SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.HotReloadSkippedRunning", "Hot reload skipped %# - the running scene keeps the previous content", relativePath.c_str() );
        reloadDependents( relativePath );
        // 이 파일을 임포트 입력으로 적은 원본(분석 표를 읽는 음성 트랙 따위)은 임포트 잡이 역참조로 찾아 다시 임포트한다. 역참조는 잡 워커만 읽는다.
        // 언리얼은 임포트 설정이 바뀌면 리임포트하고, 유니티는 임포터 설정 해시가 바뀌면 다시 임포트한다. 여기서는 입력 해시가 스탬프 대조에서 어긋남을 잡는다.
        // 워커 임포터의 원본은 저장(`applySavedAsset`)으로만 여기 온다. `.meta` 만 고친 저장(리맵 지우기)은 원본 감시 사건이 없으니 여기서 임포트를 올린다.
        requestSourceImport( relativePath, route._pfnImportBatch );
    }

    void AssetHotReloadSubsystem::applySavedAsset( string_view assetID )
    {
        // 문서 경로는 에셋 id 이거나 디스크 절대 경로(시나리오의 `Automation/` 임시 문서)다 — 디스크 경로를 에셋 id 변환에 넘기면 오류(`AssetPaths.WriteNotAssetID`)다.
        if ( AbsolutePath::isStrictAbsolute( assetID ) )
        {
            (void)reloadChangedAsset( AssetID{ assetID } ); // 결과는 다시 읽기가 추적기에 적는다(`reloadCaches`)
            return;
        }
        const optional<DiskPath> diskPath     = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetID );
        const string             relativePath = diskPath.has_value() ? AssetHotReloadSubsystemInternal::makeTreePath( diskPath->str() ) : string{};
        if ( relativePath.empty() )
        {
            // 트리(콘텐츠 루트 · 작업 도메인 · 원본 도메인) 밖(시나리오의 `Automation/` 임시 문서 · 그 밖의 붙인 디스크 도메인)은 감시도 색인도 없다 — 그 캐시만 다시 읽는다(예전 패널의 저장 뒤 리로드와 같다).
            (void)reloadChangedAsset( AssetID{ assetID } ); // 결과는 다시 읽기가 추적기에 적는다(`reloadCaches`)
            return;
        }
        const expected<uint64> contentHash = ContentHash::computeFile( *diskPath );
        if ( contentHash.has_value() ) // 읽지 못하면 적용 기록을 두지 않는다 — 감시가 알리는 다음 변경을 다시 적용한다
            _mapAppliedContentHash[PathUtil::normalizePath( relativePath ).str()] = *contentHash;
        applyChangedFile( relativePath );
    }

    bool AssetHotReloadSubsystem::isAlreadyApplied( const string& relativePath ) const
    {
        PathUtil::normalizePathInto( relativePath, _keyScratch );
        const auto itApplied = _mapAppliedContentHash.find( _keyScratch );
        if ( itApplied == _mapAppliedContentHash.end() )
            return false;
        const expected<uint64> contentHash = ContentHash::computeFile( AssetPaths::joinContentPath( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), relativePath ) );
        return contentHash.has_value() && *contentHash == itApplied->second; // 읽지 못한 파일은 적용했다고 보지 않는다
    }

    void AssetHotReloadSubsystem::reloadDependents( const string& relativePath )
    {
        const string            assetID = PathUtil::normalizePath( relativePath ).str();
        const EditorAssetIndex& index   = _pReferenceTracker->getIndex();
        if ( index.isReady() == false )
        {
            _listPendingCascade.push_back( relativePath ); // `update` 가 스캔 뒤에 돌린다
            return;
        }
        vector<string> listDependent;
        if ( index.planDependents( assetID, &AssetHotReloadSubsystem::shouldInlineReferences, listDependent ) == false )
            return; // 순환 — 계획이 오류를 남겼다
        // 로드된 참조자가 없으면 연쇄할 것이 없다 — 이 파일은 열지 않고 색인은 워커 읽기가 맞춘다(묶음 수천 개에도 에디터 스레드에서 파일을 읽지 않는다).
        const bool bAnyHeld = ContainerUtil::containsIf( listDependent, []( const string& dependentID )
        { return isHeldInCaches( EditorAssetTypeRegistry::findReloadRoute( dependentID ), AssetID{ dependentID } ); } );
        if ( bAnyHeld == false )
            return;
        // 펼쳐 넣는 종류면 바뀐 파일의 참조를 먼저 맞추고 다시 계획한다 — 부모를 바꿨으면 새 사슬로 순환을 본다(워커 읽기는 다음 `update` 라 늦다).
        if ( shouldInlineReferences( assetID ) )
        {
            _pReferenceTracker->refreshFile( assetID );
            if ( index.planDependents( assetID, &AssetHotReloadSubsystem::shouldInlineReferences, listDependent ) == false )
                return;
        }
        for ( const string& dependentID : listDependent )
        {
            const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( dependentID );
            const AssetID          dependentAssetID{ dependentID };
            if ( isHeldInCaches( route, dependentAssetID ) == false )
                continue; // 로드되지 않았다 — 다음에 읽는 쪽이 새 내용으로 펼친다
            SW_LOG_INFO_ID( "AssetHotReloadSubsystem.CascadeReload", "Cascade reload: %# (inlines %#)", dependentID.c_str(), assetID.c_str() );
            if ( reloadCaches( route, dependentAssetID ) == ReloadResult::Reloaded )
                ++_cascadeReloadCount;
        }
    }

    bool AssetHotReloadSubsystem::shouldInlineReferences( string_view assetID )
    {
        return EditorAssetTypeRegistry::findReloadRoute( assetID )._referenceUse == AssetReferenceUse::InlinedAtLoad;
    }

    bool AssetHotReloadSubsystem::isHeldInCaches( const AssetReloadRoute& route, const AssetID& assetID )
    {
        AssetManager* pAssetManager = EditorSubsystem::findSubsystem<AssetManager>();
        if ( route._pCacheTypeName == nullptr || pAssetManager == nullptr )
            return false;
        const AssetManager::CacheRegistry& cacheRegistry = pAssetManager->getCacheRegistry();
        if ( route._pCacheTypeName[0] != '\0' )
        {
            const AssetCacheBase* pCache = cacheRegistry.findAssetCache( route._pCacheTypeName );
            return pCache != nullptr && pCache->isCached( assetID.view() );
        }
        for ( AssetCacheBase* pCache : cacheRegistry.getAllAssetCache() )
        {
            if ( cacheRegistry.findReloadFunction( pCache ) != nullptr && pCache->isCached( assetID.view() ) )
                return true;
        }
        return false;
    }

    void AssetHotReloadSubsystem::requestSourceImport( string_view relativePath, AssetSourceBatchImporterFunction pfnImport )
    {
        _importQueue.request( relativePath, pfnImport );
    }

    void AssetHotReloadSubsystem::pollImportJob()
    {
        EditorAssetImportResult result{};
        const AsyncLoadState    poll = _importQueue.poll( result );
        if ( poll == AsyncLoadState::Pending )
            return;
        if ( poll == AsyncLoadState::Ready )
            finishImport( result );

        if ( _importQueue.getQueuedCount() > 0 )
            _importQueue.start();
        else if ( _importQueue.isInFlight() == false )
            flushDeferredFiles();
    }

    void AssetHotReloadSubsystem::finishImport( EditorAssetImportResult& result )
    {
        const vector<EditorAssetImportItem> listRunning = _importQueue.takeRunning();
        size_t                              skippedCount{ 0 };
        for ( size_t index = 0; index < result._listItem.size(); ++index )
        {
            const AssetSourceBatchItem& itemResult = result._listItem[index];
            if ( itemResult._bRan == false )
            {
                // 취소로 건너뛴 원본 — 다시 올린다(그 사이 같은 원본이 또 올라왔으면 합쳐진다).
                ++skippedCount;
                if ( index < listRunning.size() )
                    requestSourceImport( listRunning[index]._relativePath, listRunning[index]._pfnImport );
                continue;
            }
            if ( index < listRunning.size() && listRunning[index]._pfnImport == nullptr )
                continue; // 바뀐 입력(역참조만 찾았다)은 원본 임포트로 세지 않는다
            _importQueue.recordFinished();
            // 손 에셋을 덮게 되어 멈춘 원본 — 사람이 있는 실행이면 확인 창이 묻는다. 자동 실행은 잡이 남긴 오류 로그가 실패 보고다.
            const bool bAskOverwrite = itemResult._listOverwriteTarget.empty() == false && index < listRunning.size() && EditorSubsystem::getSubsystem<CommandLine>().isAutomatedRun() == false &&
                                       _overwriteQuestions.contains( itemResult._relativePath ) == false;
            if ( bAskOverwrite )
                _overwriteQuestions.add( listRunning[index], itemResult._listOverwriteTarget );
            if ( itemResult._bHandled == false )
            {
                // 임포터가 원본으로 보지 않은 파일 — 옛 길처럼 캐시가 다시 읽는다. 표가 임포터를 달아 둔 파일에서만 일어난다.
                const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( itemResult._relativePath );
                if ( reloadCaches( route, AssetHotReloadSubsystemInternal::toAssetID( itemResult._relativePath ) ) == ReloadResult::Failed )
                    SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.HotReloadSkippedRunning", "Hot reload skipped %# - the running scene keeps the previous content", itemResult._relativePath.c_str() );
            }
        }
        SW_LOG_INFO_ID( "AssetHotReloadSubsystem.AssetImportFinishedSource", "Asset import finished: %# source(s)%#", result._listItem.size() - skippedCount, result._bCanceled ? " (canceled; the rest runs again)" : "" );
        // 바뀐 파일을 입력으로 적은 원본 — 그 원본의 임포터로 다음 잡에 올린다(대조가 입력 바이트로 어긋남을 잡는다).
        for ( const string& dependent : result._listDependent )
        {
            const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( dependent );
            if ( route._pfnImportBatch != nullptr )
                requestSourceImport( dependent, route._pfnImportBatch );
        }
    }

    void AssetHotReloadSubsystem::answerOverwrite( bool bOverwrite )
    {
        const vector<OverwriteQuestion> listQuestion = _overwriteQuestions.takeAll();
        for ( const OverwriteQuestion& question : listQuestion )
        {
            if ( bOverwrite == false )
            {
                SW_LOG_INFO_ID( "AssetHotReloadSubsystem.OverwriteDeclined", "Kept %# file(s) - '%#' stays unimported", question._listTarget.size(), question._item._relativePath.c_str() );
                continue;
            }
            // 지우지 못한 파일이 남으면 다시 거절된다 — 까닭은 지우기가 오류로 남겼다.
            if ( AssetImportPipeline::removeOverwriteTargets( question._listTarget ) )
                requestSourceImport( question._item._relativePath, question._item._pfnImport );
        }
    }

    void AssetHotReloadSubsystem::appendQuestionPaths( const vector<OverwriteQuestion>& listQuestion, vector<string>& inoutListPath )
    {
        unordered_set<string> uniquePath; // 목록은 대량 변경 뒤 파일 수만큼 길 수 있어 질문마다 훑지 않는다
        for ( const string& path : inoutListPath )
        {
            uniquePath.insert( path );
        }
        for ( const OverwriteQuestion& question : listQuestion )
        {
            if ( uniquePath.insert( question._item._relativePath ).second )
                inoutListPath.push_back( question._item._relativePath );
        }
    }

    void AssetHotReloadSubsystem::flushDeferredFiles()
    {
        if ( _listDeferredFile.empty() )
            return;
        // 처리 차례는 결과와 무관하다 — 임포트가 모두 끝나 파일은 이미 마지막 내용이고, 캐시는 파일마다 제자리에서 다시 읽는다.
        vector<string> listFile = std::move( _listDeferredFile );
        _listDeferredFile.clear();
        VectorUtil::sortUnique( listFile );
        for ( const string& relativePath : listFile )
        {
            handleChangedFile( relativePath );
        }
    }

    ReloadResult AssetHotReloadSubsystem::reloadChangedAsset( const AssetID& assetID )
    {
        const string_view      relativePath = assetID.view();
        const AssetReloadRoute route        = EditorAssetTypeRegistry::findReloadRoute( relativePath );
        // 워커 임포터의 원본은 임포트 잡이 임포트한다(`onAssetFileChanged`). 에디터 스레드에서 동기로 돌리지 않는다.
        if ( route._pfnImportBatch != nullptr )
            return ReloadResult::NotTracked;
        // 소스를 임포트하는 종류는 임포트하는 것이 리로드다 — 임포트된 결과의 쓰기가 다음 감시 이벤트로 온다(그 결과를 읽는 캐시가 없어도 임포트는 한다).
        if ( route._pfnImportSource != nullptr && route._pfnImportSource( editor::EditorSubsystem::getSubsystem<AssetPaths>(), relativePath ) )
        {
            if ( HotReloadTrackerSubsystem* const pTracker = EditorSubsystem::findSubsystem<HotReloadTrackerSubsystem>() )
                pTracker->record( HotReloadType::Asset, relativePath, ReloadResult::Reloaded );
            return ReloadResult::Reloaded;
        }
        return reloadCaches( route, assetID );
    }

    ReloadResult AssetHotReloadSubsystem::reloadCaches( const AssetReloadRoute& route, const AssetID& assetID )
    {
        const string_view  relativePath = assetID.view();
        const utf8*        pReason      = "";
        const Stopwatch    stopwatch;
        const ReloadResult result  = AssetHotReloadSubsystemInternal::reloadCacheEntries( route, assetID, pReason );
        const Duration     elapsed = stopwatch.getElapsed();
        if ( result == ReloadResult::Reloaded )
        {
            GameObjectManager* pObjects = EditorSceneUtil::getActiveObjectManager();
            if ( pObjects != nullptr )
                (void)AssetHotReloadSubsystemInternal::notifyAssetUsers( *pObjects, relativePath );
            // 미리보기 씬(프리팹 · 머티리얼 · 캐릭터 창)도 같은 에셋을 쓴다 — 빼면 게임 뷰는 새것, 열린 편집기는 옛것을 보인다.
            SceneSubsystem* const pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
            uint32                previewUsers  = 0;
            if ( pSceneManager != nullptr )
            {
                for ( const SceneSubsystem::PreviewEntry& preview : pSceneManager->getPreviewScenes() )
                {
                    GameObjectManager* const pPreviewObjects = preview._scene->getObjectManager();
                    if ( pPreviewObjects != nullptr )
                        previewUsers += AssetHotReloadSubsystemInternal::notifyAssetUsers( *pPreviewObjects, relativePath );
                }
            }
            if ( previewUsers > 0 )
                SW_LOG_INFO_ID( "AssetHotReloadSubsystem.PreviewUsersNotified", "%# preview component(s) use the reloaded '%#'", previewUsers, relativePath );
        }
        // 결과를 적는 한 곳 — 실패(캐시가 파일을 읽지 못해 이전 판으로 돈다)도 여기서 적는다. NotTracked 는 집계가 버린다.
        if ( HotReloadTrackerSubsystem* const pTracker = EditorSubsystem::findSubsystem<HotReloadTrackerSubsystem>() )
        {
            pTracker->record( HotReloadType::Asset, relativePath, result, pReason );
            if ( result != ReloadResult::NotTracked )
                pTracker->recordElapsed( HotReloadType::Asset, elapsed ); // 캐시 다시 읽기만 — 사용자 알림(onPropertyChanged)은 뺀다
        }
        return result;
    }

    // ------------------------------------------------------------------------------
    // ImportQueue
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::ImportQueue::ImportQueue()
        : _pJob{ make_unique<EditorAssetImportJob>() }
        , _listQueued{}
        , _listRunning{}
        , _finishedCount{ 0 }
        , _bInFlight{ SW_FALSE }
    {
    }

    void AssetHotReloadSubsystem::ImportQueue::request( string_view relativePath, AssetSourceBatchImporterFunction pfnImport )
    {
        // 겹친 원본은 `start` 가 한 번에 접는다. 체크아웃 한 번에 원본이 수천 개 올라오므로 여기서 목록을 훑으면 O(N^2) 이다.
        const EditorAssetImportItem& item = _listQueued.emplace_back( EditorAssetImportItem{ PathUtil::normalizeSeparators( relativePath ), pfnImport } );
        // 진행 중인 원본 하나는 끝까지 간다. 그 결과 파일은 임포트가 모두 끝날 때까지 읽히지 않는다(`routeChangedFile` 의 미룸).
        if ( _bInFlight && std::binary_search( _listRunning.begin(), _listRunning.end(), item, &AssetHotReloadSubsystemInternal::isImportPathBefore ) )
            _pJob->cancel();
    }

    void AssetHotReloadSubsystem::ImportQueue::start()
    {
        // 임포트 차례는 결과와 무관하다 — 잡이 임포터마다 묶어 돌리고 결과는 번호로 되돌린다. 같은 경로는 임포터도 같아 어느 것이 남아도 된다.
        VectorUtil::sortUnique( _listQueued, &AssetHotReloadSubsystemInternal::isImportPathBefore );
        vector<EditorAssetImportItem> listItem    = _listQueued;
        const size_t                  sourceCount = listItem.size();
        // 경로 상태 · 작업 시스템은 여기(에디터 스레드)서 찾아 워커에 넘긴다 — 워커는 에디터 서비스 범위를 읽지 않는다.
        if ( _pJob->request( std::move( listItem ), editor::EditorSubsystem::getSubsystem<AssetPaths>(), editor::EditorSubsystem::findSubsystem<TaskSubsystem>() ) == false )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportJobStill", "Asset import job is still running - %# source(s) wait for the next frame", sourceCount );
            return;
        }
        _listRunning = std::move( _listQueued );
        _listQueued.clear();
        _bInFlight = SW_TRUE;
        SW_LOG_INFO_ID( "AssetHotReloadSubsystem.AssetImportStartedChanged", "Asset import started: %# changed source(s)", sourceCount );
    }

    AsyncLoadState AssetHotReloadSubsystem::ImportQueue::poll( EditorAssetImportResult& outResult )
    {
        const AsyncLoadState state = _pJob->take( outResult );
        const bool           bLost = state != AsyncLoadState::Pending && state != AsyncLoadState::Ready && _bInFlight;
        if ( bLost )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportJobLost", "Asset import job lost its result - dropping the %# running source(s)", _listRunning.size() );
            (void)takeRunning();
        }
        return state;
    }

    vector<EditorAssetImportItem> AssetHotReloadSubsystem::ImportQueue::takeRunning()
    {
        _bInFlight                             = SW_FALSE;
        vector<EditorAssetImportItem> listItem = std::move( _listRunning );
        _listRunning.clear();
        return listItem;
    }

    void AssetHotReloadSubsystem::ImportQueue::appendPaths( vector<string>& outListPath ) const
    {
        for ( const EditorAssetImportItem& item : _listRunning )
        {
            outListPath.push_back( item._relativePath );
        }
        for ( const EditorAssetImportItem& item : _listQueued )
        {
            outListPath.push_back( item._relativePath );
        }
    }

    void AssetHotReloadSubsystem::ImportQueue::shutdown()
    {
        // 진행 중인 원본 하나만 끝까지 가고 나머지는 건너뛴다.
        _pJob->cancel();
        EditorAssetImportResult discarded{};
        (void)_pJob->waitAndTake( discarded ); // 결과는 버린다 — 끝나는 순간 돌아온다(1 ms 잠자기 폴링을 대신한다)
        _listQueued.clear();
        (void)takeRunning();
    }

    // ------------------------------------------------------------------------------
    // ChangedPaths
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::ChangedPaths::ChangedPaths()
        : _listPath{}
        , _serial{ 0 }
        , _bUnknown{ SW_FALSE }
    {
    }

    void AssetHotReloadSubsystem::ChangedPaths::add( const string& assetID )
    {
        if ( _bUnknown )
            return;
        _listPath.push_back( assetID );
        if ( _listPath.size() <= 2 * kMaxTrackedChangedPaths )
            return;
        // 한도는 겹치지 않는 파일 수다. 한도의 두 배까지 쌓은 뒤에만 접어, 같은 파일이 되풀이 바뀌어도 사건마다 정렬하지 않는다.
        VectorUtil::sortUnique( _listPath );
        if ( _listPath.size() > kMaxTrackedChangedPaths )
            _bUnknown = SW_TRUE;
    }

    bool AssetHotReloadSubsystem::ChangedPaths::take( vector<string>& outListPath )
    {
        outListPath = std::move( _listPath );
        VectorUtil::sortUnique( outListPath );
        const bool bKnown = _bUnknown == false && outListPath.size() <= kMaxTrackedChangedPaths;
        if ( bKnown == false )
            outListPath.clear();
        discard();
        return bKnown;
    }

    void AssetHotReloadSubsystem::ChangedPaths::discard()
    {
        _listPath.clear();
        _bUnknown = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // IdentityReader
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::IdentityReader::IdentityReader()
        : _pRules{}
        , _pJob{ make_unique<EditorBackgroundJob<AssetIdentityReadInput, vector<AssetIndexEntry>>>() }
        , _listQueuedID{}
    {
    }

    void AssetHotReloadSubsystem::IdentityReader::loadRules()
    {
        const shared_ptr<AssetIdentityRules> pRules = make_shared<AssetIdentityRules>();
        if ( AssetIdentityProjectRules::load( ProcessRoots::get()._project, *pRules ) )
            _pRules = pRules;
    }

    void AssetHotReloadSubsystem::IdentityReader::queue( const string& assetID )
    {
        if ( _pRules == nullptr )
            return;
        // 원본 곁의 서술이 바뀌면 정체성은 원본의 것이다.
        _listQueuedID.push_back( AssetMeta::isSidecarPath( assetID ) ? string( AssetMeta::getSourcePath( assetID ) ) : assetID );
    }

    void AssetHotReloadSubsystem::IdentityReader::poll( bool bFlush )
    {
        vector<AssetIndexEntry> listRecord;
        const AsyncLoadState    poll = bFlush ? _pJob->waitAndTake( listRecord ) : _pJob->take( listRecord );
        if ( poll == AsyncLoadState::Pending && bFlush == false )
            return;
        if ( _pRules != nullptr && _listQueuedID.empty() == false )
        {
            // 같은 GUID 를 가진 파일이 둘이면 나중에 읽은 것이 색인에 남는다 — 경로 차례라 OS 사건의 차례에 매이지 않는다.
            vector<string> listTargetID = std::move( _listQueuedID );
            _listQueuedID.clear();
            VectorUtil::sortUnique( listTargetID );
            AssetIdentityReadInput input{};
            input._pRules = _pRules;
            input._listRead.reserve( listTargetID.size() );
            const AbsolutePath& contentRoot = editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath();
            for ( string& targetID : listTargetID )
            {
                AbsolutePath absPath = AssetPaths::joinContentPath( contentRoot, targetID ); // 글 잇기만 한다 — 디스크는 워커가 본다
                input._listRead.push_back( AssetIdentityRead{ std::move( absPath ), std::move( targetID ) } );
            }
            if ( bFlush )
                AssetIdentityReadInput::readAll( input, listRecord ); // 종료 길이라 프레임이 없다 — 다음 인스턴스가 이어받지 않으므로 여기서 읽는다
            else
                _pJob->start<&AssetIdentityReadInput::runReadJob>( "AssetIdentityRead", std::move( input ) );
        }
        for ( const AssetIndexEntry& record : listRecord )
        {
            AssetIndex::record( record._guid, record._assetID );
        }
    }

    // ------------------------------------------------------------------------------
    // GraphRefresh
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::GraphRefresh::GraphRefresh()
        : _pJob{ make_unique<EditorBackgroundJob<const AssetPaths*, bool>>() }
        , _changedPath{}
        , _bRequested{ SW_FALSE }
        , _bRunning{ SW_FALSE }
    {
    }

    bool AssetHotReloadSubsystem::requestMaterialGraphRefresh( const AssetPaths& /*assetPaths*/, string_view relativePath )
    {
        editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>()._graphRefresh.request( relativePath );
        return true;
    }

    void AssetHotReloadSubsystem::GraphRefresh::request( string_view relativePath )
    {
        _changedPath = string{ relativePath };
        _bRequested  = SW_TRUE;
    }

    void AssetHotReloadSubsystem::GraphRefresh::poll()
    {
        if ( _bRunning )
        {
            bool bAllRefreshed = false;
            if ( _pJob->take( bAllRefreshed ) == AsyncLoadState::Pending )
                return;
            _bRunning = SW_FALSE;
        }
        if ( _bRequested == SW_FALSE )
            return;
        _bRequested = SW_FALSE;
        _bRunning   = SW_TRUE;
        _pJob->start<&AssetHotReloadSubsystemInternal::refreshGraphs>( "MaterialGraphRefresh", &editor::EditorSubsystem::getSubsystem<AssetPaths>() );
    }

    // ------------------------------------------------------------------------------
    // OverwriteQuestions
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::OverwriteQuestions::OverwriteQuestions()
        : _listQuestion{}
        , _generation{ 0 }
    {
    }

    bool AssetHotReloadSubsystem::OverwriteQuestions::contains( const string& relativePath ) const
    {
        return ContainerUtil::containsIf( _listQuestion, [&relativePath]( const OverwriteQuestion& question )
        { return question._item._relativePath == relativePath; } );
    }

    void AssetHotReloadSubsystem::OverwriteQuestions::add( const EditorAssetImportItem& item, const vector<AbsolutePath>& listTarget )
    {
        _listQuestion.push_back( OverwriteQuestion{ item, listTarget } );
        ++_generation;
    }

    vector<AssetHotReloadSubsystem::OverwriteQuestion> AssetHotReloadSubsystem::OverwriteQuestions::takeAll()
    {
        vector<OverwriteQuestion> listQuestion = std::move( _listQuestion );
        _listQuestion.clear();
        ++_generation;
        return listQuestion;
    }

    // ------------------------------------------------------------------------------
    // ContentWatchFence
    // ------------------------------------------------------------------------------
    AssetHotReloadSubsystem::ContentWatchFence::ContentWatchFence()
        : _importDeadline{}
        , _lastPollTime{}
        , _markerWait{}
        , _prepareCount{ AutomationScratchWorkspace::getPrepareCount() }
        , _armedCount{ 0 }
        , _bWaiting{ SW_FALSE }
        , _bSeen{ SW_FALSE }
    {
    }

    bool AssetHotReloadSubsystem::ContentWatchFence::poll( bool bImportBusy )
    {
        using Internal                = AssetHotReloadSubsystemInternal;
        const AbsolutePath markerPath = Internal::makeFenceMarkerPath();
        if ( _bWaiting == false )
        {
            const uint64 prepareCount = AutomationScratchWorkspace::getPrepareCount();
            if ( prepareCount == _prepareCount )
                return false;
            // 사본을 새로 만들었다 — 감시 트리에 표지를 쓰고 그 사건이 오기를 기다린다.
            _armedCount = prepareCount;
            _bSeen      = SW_FALSE;
            if ( FileUtil::writeFile( markerPath, "fence" ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.CouldNotWriteFence", "[ContentWatchFence] could not write the fence marker %# - the content index may be read before the file watch reports the scratch copy", markerPath.str() );
                _prepareCount = prepareCount;
                return false;
            }
            _bWaiting     = SW_TRUE;
            _lastPollTime = MonotonicClock::now();
            _markerWait   = Duration::zero();
            return true;
        }
        const MonotonicNanoseconds now = MonotonicClock::now();
        _markerWait += MathUtil::min( now - _lastPollTime, Internal::kFenceMaxPollStep );
        _lastPollTime = now;
        if ( _bSeen == false && _markerWait < Internal::kFenceTimeout )
            return true;
        if ( _bSeen == false )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.FileWatchDidNot", "[ContentWatchFence] the file watch did not report the fence marker within %# ms - the scenario starts anyway", Internal::kFenceTimeout.toMilliseconds() );
        }
        else if ( bImportBusy )
        {
            // 표지 앞의 사본 쓰기가 일으킨 원본 임포트가 워커에서 돈다. 임포트가 끝나기 전에 시작하면 시나리오가 낡은 결과(옛 DDS · 메시)를 읽는다.
            if ( _importDeadline.has_value() == false )
                _importDeadline = now + Internal::kFenceImportTimeout;
            if ( now < *_importDeadline )
                return true;
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportDidNot", "[ContentWatchFence] the asset import did not finish within %# ms - the scenario starts anyway", Internal::kFenceImportTimeout.toMilliseconds() );
        }
        _importDeadline.reset();
        (void)FileUtil::removeFile( markerPath ); // 표지는 한 번 쓰고 지운다 — 못 지워도 다음 울타리가 덮어쓴다
        _bWaiting     = SW_FALSE;
        _prepareCount = _armedCount;
        return false;
    }

    // 사본을 감시가 알리기 전에 시나리오가 콘텐츠 색인을 읽으면 낡은 색인이 맞다고 보인다 — 시작 전에 표지 사건으로 한 번 기다린다.
    SW_STATIC_REGISTRATION( AutomationBlocker, contentWatchFence, "ContentWatchFence", &AssetHotReloadSubsystemInternal::getFenceReadiness, AutomationBlockScope::Start );

    // 원본 임포트는 워커에서 돈다 — 시나리오가 원본을 쓴 뒤 결과를 읽으려면 임포트가 끝난 것을 알아야 한다. `Busy` 는 0 이 될 때까지, `FinishedCount` 는 시작 값보다 커질 때까지 기다린다.
    SW_AUTOMATION_WALL_WATCH( editorAssetImportBusy, "Editor.AssetImportBusy", "1 while a changed source (model, texture, heightfield) is being imported or waits for the import",
                              &AssetHotReloadSubsystemInternal::tryGetImportBusy, &AssetHotReloadSubsystemInternal::getImportActivity, Simulation );
    // 활동 수 없음: 기다리는 값이 끝난 수 그 자체다 — 임포터는 워커에서 원본 하나를 한 번에 돌아 그 사이의 진척을 내지 않는다.
    SW_AUTOMATION_WALL_WATCH( editorAssetImportFinishedCount, "Editor.AssetImportFinishedCount", "Changed sources whose import finished (success or failure) in this editor session",
                              &AssetHotReloadSubsystemInternal::tryGetImportFinishedCount, nullptr, Simulation );
    // 연쇄 리로드는 파일 감시가 부모 저장을 알린 뒤에 돈다 — 감시는 바깥 일(OS 파일 감시)이라 벽시계로 기다린다(`SW_AUTOMATION_WALL_WATCH`).
    // 활동 수 없음: OS 파일 감시 알림 하나를 기다린다 — 알림 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorAssetCascadeReloadCount, "Editor.AssetCascadeReloadCount", "Assets reloaded because an asset they inline at load (a _base parent) changed",
                              &AssetHotReloadSubsystemInternal::tryGetCascadeReloadCount, nullptr, Simulation );

    SW_EDITOR_SUBSYSTEM( AssetHotReloadSubsystem );
} // namespace sw::editor
