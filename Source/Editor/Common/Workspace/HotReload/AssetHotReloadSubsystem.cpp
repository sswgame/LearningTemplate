#include "pch.h"

#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/AssetReload/HotReloadKind.h"
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Asset/EditorFileTransaction.h"
#include "Editor/Common/Config/EditorToolDefaults.h"
#include "Editor/Common/EditorSceneIterationAccess.h"
#include "Editor/Common/Workspace/Asset/EditorAssetImportJob.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetReferenceTracker.h"
#include "Editor/Common/Workspace/Undo/UndoStep.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/AssetCacheBase.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"
#include "Engine/Serialization/Serializer/Archive.h"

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

            /** @brief 감시 울타리 표지 파일 이름입니다(작업 도메인 폴더 바로 아래 — 이 프로세스의 실행 뿌리 안이라 다른 에디터와 겹치지 않는다). */
            static constexpr const utf8* kFenceFileName = "contentfence.tmp";
            /** @brief 표지 사건을 기다리는 시한입니다. 감시는 보통 몇 ms 안에 알린다. */
            static constexpr Duration kFenceTimeout = Duration::fromSeconds( 5 );
            /** @brief 표지 사건 뒤에 사본이 일으킨 임포트가 끝나기를 기다리는 시한입니다. 텍스처 압축은 큰 이미지 하나에 수십 초 걸릴 수 있다. */
            static constexpr Duration kFenceImportTimeout = Duration::fromSeconds( 120 );

            /** @brief 맡김 칸(`IModuleStateTable`)에 둘 바뀐 파일 목록의 키와 형식 판입니다. */
            static constexpr string_view kPendingStoreKey = "editor.assetHotReload.pending";
            static constexpr FormatDesc  kPendingFormat{ "EDHR" };

            /** @brief 에디터 범위가 없으면 nullptr 입니다(감시 값은 에디터 없는 호스트에도 등록돼 있다). 컨텍스트가 있는데 서비스가 없으면 버그라 멈춘다. */
            static AssetHotReloadSubsystem* findHotReload()
            {
                const bool bEditorActive = editor::isEditorShellActive();
                return bEditorActive ? &editor::getSubsystem<AssetHotReloadSubsystem>() : nullptr;
            }

            /** @brief 감시 값 `Editor.AssetImportBusy` — 원본 임포트가 돌거나 기다리면 1 입니다. 시나리오가 임포트가 끝나기를 기다린다. */
            [[nodiscard]] static bool readImportBusy( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = findHotReload();
                outValue                                  = pHotReload != nullptr && pHotReload->isImportBusy() ? 1.0 : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.AssetCascadeReloadCount` — 연쇄로 다시 읽은 에셋의 누적 수입니다(부모를 고친 뒤 자식이 다시 읽혔는지 시나리오가 기다린다). */
            [[nodiscard]] static bool readCascadeReloadCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = findHotReload();
                outValue                                  = pHotReload != nullptr ? static_cast<float64>( pHotReload->getCascadeReloadCount() ) : 0.0;
                return true;
            }

            /** @brief `Editor.AssetImportBusy` 의 활동 수 — 끝난 원본 임포트의 누적 수입니다. 기다리는 원본이 여럿이면 하나씩 끝날 때마다 오른다. */
            [[nodiscard]] static uint64 readImportActivity( const GameObjectManager* /*pManager*/ )
            {
                const AssetHotReloadSubsystem* pHotReload = findHotReload();
                return pHotReload != nullptr ? pHotReload->getFinishedImportCount() : 0u;
            }

            /** @brief 감시 값 `Editor.AssetImportFinishedCount` — 끝난 원본 임포트의 누적 수입니다(`WaitUntil` 이 임포트가 시작돼 끝난 것을 알아본다). */
            [[nodiscard]] static bool readImportFinishedCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const AssetHotReloadSubsystem* pHotReload = findHotReload();
                outValue                                  = pHotReload != nullptr ? static_cast<float64>( pHotReload->getFinishedImportCount() ) : 0.0;
                return true;
            }

            /**
             * @brief 디스크 경로 @p diskPath 의 에셋 id 를 디스크 표기(대소문자 그대로, `/` 구분)로 돌려줍니다 — 감시 사건과 저장이 같은 규칙으로 쓴다. 트리 밖이면 빈 글입니다.
             * @details 콘텐츠 루트 · 작업 도메인 · 원본 뿌리를 한 규칙(`AssetPaths::toContentAssetID`, 짝은 `joinContentPath`)으로 푼다.
             */
            static string makeTreePath( string_view diskPath ) { return AssetPaths::toContentAssetID( editor::getSubsystem<AssetPaths>().getRootFolderPath(), diskPath ); }

            /** @brief 감시 사건의 트리 표기(`makeTreePath`)입니다. 사건의 `_folder` 는 감시 루트(콘텐츠 루트 · 작업 도메인 폴더 · 원본 폴더)이고 `_filename` 은 그 아래 상대 경로다(`FileWatcher::pushChange`). */
            static string makeEventPath( const FileChangeEvent& changeEvent ) { return makeTreePath( changeEvent.makePath().str() ); }

            /** @brief 울타리 표지 파일의 절대 경로입니다. */
            static AbsolutePath makeFenceMarkerPath() { return AssetPaths::getScratchFolderPath().join( kFenceFileName ); }

            /**
             * @brief 감시 사건이 울타리 표지 파일의 것이면 true 입니다 — 바뀐 파일로 세지 않는다(에셋이 아니다).
             * @details 이름만 견주면 다른 폴더의 같은 이름이 맞는다 — 전체 경로로 견준다(디스크 경로라 OS 규칙, 접은 키는 리눅스에서 대소문자만 다른 폴더를 같게 본다).
             */
            static bool isFenceMarkerEvent( const FileChangeEvent& changeEvent )
            {
                const string_view leafName = PathText::getFileNamePart( changeEvent._filename );
                return leafName == kFenceFileName && changeEvent.makePath().isSamePath( makeFenceMarkerPath() );
            }

            /** @brief 시작 차단 조건 — 시나리오 사본 폴더를 새로 만든 뒤 파일 감시가 그 쓰기를 알릴 때까지 진행 중입니다. 에디터가 없으면 해당 없음입니다. */
            static AutomationReadiness readFenceReadiness()
            {
                AssetHotReloadSubsystem* pHotReload = findHotReload(); // 에디터 범위가 없으면 nullptr — 막지 않는다
                if ( pHotReload == nullptr )
                    return AutomationReadiness::notApplicable();
                return pHotReload->pollContentWatchFence() ? AutomationReadiness::waiting( 0, "the file watch has not reported the scratch copy yet" ) : AutomationReadiness::ready();
            }

            /**
             * @brief 실제로 감시할 확장자 목록을 정합니다.
             * @details `editortooldefaults.json` 의 `_listHotReloadExtension` 이 정책이고, 다시 읽을 캐시가 있는 종류(`EditorAssetTypeRegistry`)가 한계입니다.
             *          설정이 비어 있으면 그 종류 전부를 봅니다. 설정에 처리할 수 없는 확장자가 있으면 경고하고 뺍니다.
             */
            static vector<string> resolveWatchExtensions()
            {
                // 반환 객체는 하나다 — 두 지역 변수를 각각 return 하면 NRVO 가 빠진다(`-Wnrvo`).
                vector<string>        listExtension{};
                const vector<string>& listConfigured = getEditorToolDefaults()._listHotReloadExtension;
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
                    if ( VectorUtil::containsIf( listHandled, [&extension]( const string& handled )
                    { return StringUtil::equals( handled, extension, TextCase::IgnoreCase ); } ) )
                    {
                        listExtension.push_back( extension );
                        continue;
                    }
                    SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.IgnoringHotReloadExtension", "Ignoring hot-reload extension '%#' because it has no handler (editortooldefaults.json)", extension.c_str() );
                }
                return listExtension;
            }
        };

        /** @brief 정체성 읽기 하나입니다 — 디스크 자리와 에셋 id(자리는 에디터 스레드가 지었다). */
        struct AssetIdentityRead
        {
            AbsolutePath _absPath;
            string       _assetID;
        };

        /** @brief 읽어 낸 정체성 하나입니다. */
        struct AssetIdentityRecord
        {
            AssetGUID _guid;
            string    _assetID;
        };

        /** @brief 정체성 읽기 잡의 입력입니다. 규칙은 잡이 함께 들어 에디터가 먼저 내려가도 유효하다. */
        struct AssetIdentityReadInput
        {
            shared_ptr<const AssetIdentityRules> _pRules;
            vector<AssetIdentityRead>            _listRead;
        };
    } // namespace

    /**
     * @class AssetIdentityReadJob
     * @brief 바뀐 파일의 정체성(머리 · `.meta`)을 워커에서 읽습니다. 에디터 스레드는 결과를 런타임 GUID 색인에 넣기만 한다(`AssetHotReloadSubsystem::pollIdentityJob`).
     */
    class AssetIdentityReadJob final : public EditorBackgroundJob<AssetIdentityReadInput, vector<AssetIdentityRecord>>
    {
    public:
        /** @brief @p input 의 읽기를 냅니다. 앞 잡의 결과를 꺼낸 뒤에 부른다(도는 잡의 결과는 버려진다). */
        void request( AssetIdentityReadInput&& input )
        {
            const uint32 generation = beginRequest( std::move( input ) );
            submitJob( "AssetIdentityRead", SW_DELEGATE_FUNCTION( TaskArgsDelegate, AssetIdentityReadJob::runJob ), MakeTaskArgs( _pState, generation ) );
        }

        /** @brief 읽기 본문입니다(아무 스레드). */
        static void readAll( const AssetIdentityReadInput& input, vector<AssetIdentityRecord>& outListRecord )
        {
            for ( const AssetIdentityRead& read : input._listRead )
            {
                if ( FileUtil::isRegularFile( read._absPath ) == false )
                    continue;
                const optional<AssetGUID> guid = input._pRules->readIdentity( read._absPath, read._assetID );
                if ( guid.has_value() )
                    outListRecord.push_back( AssetIdentityRecord{ *guid, read._assetID } );
            }
        }

    private:
        static void runJob( const TaskArgs& args )
        {
            const shared_ptr<State> pState     = args.get<shared_ptr<State>>( 0 );
            const uint32            generation = args.get<uint32>( 1 );
            AssetIdentityReadInput  input{};
            if ( readInput( pState, generation, input ) == false )
                return;
            vector<AssetIdentityRecord> listRecord;
            readAll( input, listRecord );
            publish( pState, generation, std::move( listRecord ) );
        }
    };

    AssetHotReloadSubsystem::AssetHotReloadSubsystem()
        : _pReferenceTracker{ make_unique<AssetReferenceTracker>() }
        , _mapAppliedContentHash{}
        , _cascadeReloadCount{ 0 }
        , _pImportJob{ make_unique<EditorAssetImportJob>() }
        , _listQueuedImport{}
        , _listRunningImport{}
        , _listDeferredFile{}
        , _listOverwriteQuestion{}
        , _uniqueSetQueuedImportKey{}
        , _uniqueSetRunningImportKey{}
        , _uniqueSetDeferredFile{}
        , _bImportInFlight{ SW_FALSE }
        , _bChangedPathsUnknown{ SW_FALSE }
        , _bFenceWaiting{ SW_FALSE }
        , _bFenceSeen{ SW_FALSE }
        , _finishedImportCount{ 0 }
        , _fenceImportDeadline{}
        , _assetWatch{}
        , _contentWatch{}
        , _scratchAssetWatch{}
        , _scratchContentWatch{}
        , _listSiblingRootWatch{}
        , _contentChangeSerial{ 0 }
        , _listChangedPath{}
        , _uniqueSetChangedPath{}
        , _pIdentityRules{}
        , _pIdentityJob{ make_unique<AssetIdentityReadJob>() }
        , _listPendingIdentity{}
        , _uniqueSetPendingIdentity{}
        , _fencePrepareCount{ AutomationScratchWorkspace::getPrepareCount() }
        , _fenceArmedCount{ 0 }
        , _fenceDeadline{}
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

        const shared_ptr<AssetIdentityRules> pIdentityRules = make_shared<AssetIdentityRules>();
        if ( pIdentityRules->load( ProcessRoots::get()._project ) )
            _pIdentityRules = pIdentityRules; // 못 읽으면 이유는 load 가 남겼다 — 색인은 기동 때 것 그대로다

        FileChangeWatcher&       fileWatch = getSubsystem<FileChangeWatcher>(); // 필수 — 에디터가 서는 호스트는 늘 개발 계층(`HostDevLayer`)을 세운다. 없으면 호스트 결함이라 멈춘다
        const FileChangeDelegate fileWatchDelegate{ SW_DELEGATE_METHOD( FileChangeDelegate, &AssetHotReloadSubsystem::onAssetFileChanged, this ) };
        const FileChangeDelegate treeWatchDelegate{ SW_DELEGATE_METHOD( FileChangeDelegate, &AssetHotReloadSubsystem::onAssetTreeChanged, this ) };
        const AbsolutePath&      rootFolder = editor::getSubsystem<AssetPaths>().getRootFolderPath();
        _assetWatch                         = fileWatch.watch( rootFolder, ScanDepth::Recursive, listExtension, fileWatchDelegate );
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
        // 원본 뿌리도 콘텐츠 루트 밖(이웃 `Content_Raw/`)이라 따로 건다. 원본은 언리얼 Auto Reimport 처럼 다시 임포트한다(산출물은 `Content/` 감시가 다시 읽는다).
        // 원본 트리가 없는 체크아웃은 걸 것이 없다.
        vector<AbsolutePath> listSiblingRoot;
        AssetPaths::collectSiblingRoots( rootFolder, listSiblingRoot );
        for ( const AbsolutePath& siblingRoot : listSiblingRoot )
        {
            if ( FileUtil::isFolder( siblingRoot ) == false )
                continue;
            _listSiblingRootWatch.push_back( fileWatch.watch( siblingRoot, ScanDepth::Recursive, listExtension, fileWatchDelegate ) );
            _listSiblingRootWatch.push_back( fileWatch.watch( siblingRoot, ScanDepth::Recursive, {}, treeWatchDelegate ) );
        }
        // 선택 조회(②): 맡김 칸이 없는 호스트(테스트 · 도구)는 이어받을 것이 없다.
        IModuleStateTable* const pStore = editor::findSubsystem<IModuleStateTable>();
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
        archive.writeFormatHead( AssetHotReloadSubsystemInternal::kPendingFormat );
        writeUndoArgument( archive, listPath );
        store.store( AssetHotReloadSubsystemInternal::kPendingStoreKey, vector<uint8>( archive.getData(), archive.getData() + archive.getSize() ) );
    }

    void AssetHotReloadSubsystem::takePendingPaths( IModuleStateTable& store, vector<string>& outListPath )
    {
        outListPath.clear();
        vector<uint8> bytes;
        if ( store.take( AssetHotReloadSubsystemInternal::kPendingStoreKey, bytes ) == false )
            return;
        Archive archive( bytes.data(), bytes.size() );
        if ( archive.validateFormatHead( AssetHotReloadSubsystemInternal::kPendingFormat ).has_value() == false || readUndoArgument( archive, outListPath ) == false )
        {
            outListPath.clear();
            SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.PendingPathsUnreadable", "The changed files the previous editor instance left could not be read - they are handled when they change again" );
        }
    }

    void AssetHotReloadSubsystem::shutdown()
    {
        // 끝내지 못한 것을 먼저 적는다 — 아래 취소가 도는 원본의 나머지를 건너뛴다(끝난 원본을 다시 올려도 내용 해시가 같아 할 일이 없다).
        vector<string> listPendingPath;
        for ( const ImportRequest& request : _listRunningImport )
        {
            VectorUtil::addUnique( listPendingPath, request._relativePath );
        }
        for ( const ImportRequest& request : _listQueuedImport )
        {
            VectorUtil::addUnique( listPendingPath, request._relativePath );
        }
        for ( const string& deferredPath : _listDeferredFile )
        {
            VectorUtil::addUnique( listPendingPath, deferredPath );
        }
        appendQuestionPaths( _listOverwriteQuestion, listPendingPath );
        _listOverwriteQuestion.clear();
        IModuleStateTable* const pStore = listPendingPath.empty() ? nullptr : editor::findSubsystem<IModuleStateTable>(); // 종료 경로라 이미 없을 수 있다
        if ( pStore != nullptr )
            storePendingPaths( *pStore, listPendingPath );

        // 도는 임포트 잡은 모듈이 내려가기 전에 끝낸다 — 내려간 모듈의 코드를 도는 워커를 남기지 않는다. 진행 중인 원본 하나만 끝까지 가고 나머지는 건너뛴다.
        if ( _pImportJob != nullptr )
        {
            _pImportJob->cancel();
            EditorAssetImportResult discarded{};
            (void)_pImportJob->waitAndTake( discarded ); // 결과는 버린다 — 끝나는 순간 돌아온다(1 ms 잠자기 폴링을 대신한다)
        }
        pollIdentityJob( true );
        _listQueuedImport.clear();
        _listRunningImport.clear();
        _uniqueSetQueuedImportKey.clear();
        _uniqueSetRunningImportKey.clear();
        _listDeferredFile.clear();
        _uniqueSetDeferredFile.clear();
        _bImportInFlight = SW_FALSE;

        _assetWatch.reset();
        _contentWatch.reset();
        _scratchAssetWatch.reset();
        _scratchContentWatch.reset();
        _listSiblingRootWatch.clear(); // 구독을 놓으면 감시가 풀린다
    }

    void AssetHotReloadSubsystem::update()
    {
        // 감시 사건은 프레임 끝에 온다(`FileChangeWatcher::update` — 개발 도구가 한 번 돌린다).
        pollImportJob();
        pollIdentityJob( false );
        // 감시 사건이 올린 변경 번호를 다음 갱신에서 색인에 반영한다(바뀐 파일만 다시 읽거나 전체 스캔).
        _pReferenceTracker->update( _contentChangeSerial, *this );
    }

    const EditorAssetIndex& AssetHotReloadSubsystem::getReferenceIndex() const
    {
        return _pReferenceTracker->getIndex();
    }

    bool AssetHotReloadSubsystem::isReferenceIndexCurrent() const
    {
        return _pReferenceTracker->isCurrent( _contentChangeSerial );
    }

    EditorAssetIndex* AssetHotReloadSubsystem::findCurrentReferenceIndex()
    {
        return _pReferenceTracker->findCurrentIndex( _contentChangeSerial );
    }

    void AssetHotReloadSubsystem::restartPendingReferenceScan()
    {
        _pReferenceTracker->restartPendingScan( _contentChangeSerial, *this );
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
                continue; // 트리 밖 — 콘텐츠 루트 안의 옛 작업 도메인 자리(`Content/scratch/`)에 남은 찌꺼기다
            ++_contentChangeSerial;
            if ( AssetHotReloadSubsystemInternal::isFenceMarkerEvent( changeEvent ) )
            {
                _bFenceSeen = SW_TRUE; // 울타리 표지 — 바뀐 파일로 세지 않는다
                continue;
            }
            // 확장자가 없는 이름은 폴더로 본다. 폴더가 생기거나 사라지거나 옮겨지면 감시 창구가 안의 파일을 하나씩 알리므로 폴더 사건은 버린다.
            if ( PathText::getExtension( changeEvent._filename ).empty() )
                continue;
            const string assetID = PathText::normalizePath( treePath ).str();
            if ( changeEvent._action != FileWatcherAction::Removed && changeEvent._action != FileWatcherAction::RenamedOldName )
                queueIdentityRead( assetID );
            if ( _bChangedPathsUnknown )
                continue;
            if ( _listChangedPath.size() >= kMaxTrackedChangedPaths )
            {
                _bChangedPathsUnknown = SW_TRUE;
                continue;
            }
            if ( _uniqueSetChangedPath.insert( assetID ).second )
                _listChangedPath.push_back( assetID );
        }
    }

    void AssetHotReloadSubsystem::queueIdentityRead( const string& assetID )
    {
        if ( _pIdentityRules == nullptr )
            return;
        // 원본 곁의 서술이 바뀌면 정체성은 원본의 것이다.
        const bool   bSidecar = StringUtil::endsWith( assetID, AssetMeta::kExtension );
        const string targetID = bSidecar ? assetID.substr( 0, assetID.size() - AssetMeta::kExtension.size() ) : assetID;
        if ( _uniqueSetPendingIdentity.insert( targetID ).second )
            _listPendingIdentity.push_back( targetID );
    }

    void AssetHotReloadSubsystem::pollIdentityJob( bool bFlush )
    {
        vector<AssetIdentityRecord> listRecord;
        const EditorJobPoll         poll = bFlush ? _pIdentityJob->waitAndTake( listRecord ) : _pIdentityJob->take( listRecord );
        if ( poll == EditorJobPoll::Running && bFlush == false )
            return;
        if ( _pIdentityRules != nullptr && _listPendingIdentity.empty() == false )
        {
            AssetIdentityReadInput input{};
            input._pRules = _pIdentityRules;
            input._listRead.reserve( _listPendingIdentity.size() );
            const AbsolutePath& contentRoot = editor::getSubsystem<AssetPaths>().getRootFolderPath();
            for ( string& targetID : _listPendingIdentity )
            {
                AbsolutePath absPath = AssetPaths::joinContentPath( contentRoot, targetID ); // 글 잇기만 한다 — 디스크는 워커가 본다
                input._listRead.push_back( AssetIdentityRead{ std::move( absPath ), std::move( targetID ) } );
            }
            _listPendingIdentity.clear();
            _uniqueSetPendingIdentity.clear();
            if ( bFlush )
                AssetIdentityReadJob::readAll( input, listRecord ); // 종료 길이라 프레임이 없다 — 다음 인스턴스가 이어받지 않으므로 여기서 읽는다
            else
                _pIdentityJob->request( std::move( input ) );
        }
        for ( const AssetIdentityRecord& record : listRecord )
        {
            AssetIndex::record( record._guid, record._assetID );
        }
    }

    bool AssetHotReloadSubsystem::takeChangedPaths( vector<string>& outListPath )
    {
        outListPath.clear();
        const bool bKnown = _bChangedPathsUnknown == false;
        if ( bKnown )
            outListPath = std::move( _listChangedPath );
        _listChangedPath.clear();
        _uniqueSetChangedPath.clear();
        _bChangedPathsUnknown = SW_FALSE;
        return bKnown;
    }

    void AssetHotReloadSubsystem::discardChangedPaths()
    {
        _listChangedPath.clear();
        _uniqueSetChangedPath.clear();
        _bChangedPathsUnknown = SW_FALSE;
    }

    bool AssetHotReloadSubsystem::pollContentWatchFence()
    {
        using Internal = AssetHotReloadSubsystemInternal;
        if ( _scratchContentWatch.isActive() == false )
            return false; // 사본(작업 도메인)을 보는 감시가 없다 — 기다릴 사건이 오지 않는다
        const AbsolutePath markerPath = Internal::makeFenceMarkerPath();
        if ( _bFenceWaiting == false )
        {
            const uint64 prepareCount = AutomationScratchWorkspace::getPrepareCount();
            if ( prepareCount == _fencePrepareCount )
                return false;
            // 사본을 새로 만들었다 — 감시 트리에 표지를 쓰고 그 사건이 오기를 기다린다.
            _fenceArmedCount = prepareCount;
            _bFenceSeen      = SW_FALSE;
            if ( FileUtil::writeFile( markerPath, "fence" ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.CouldNotWriteFence", "[ContentWatchFence] could not write the fence marker %# - the content index may be read before the file watch reports the scratch copy", markerPath.str() );
                _fencePrepareCount = prepareCount;
                return false;
            }
            _bFenceWaiting = SW_TRUE;
            _fenceDeadline = MonotonicClock::now() + Internal::kFenceTimeout;
            return true;
        }
        const bool bTimedOut = MonotonicClock::now() >= _fenceDeadline;
        if ( _bFenceSeen == false && bTimedOut == false )
            return true;
        if ( _bFenceSeen == false )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.FileWatchDidNot", "[ContentWatchFence] the file watch did not report the fence marker within %# ms - the scenario starts anyway", Internal::kFenceTimeout.toMilliseconds() );
        }
        else if ( isImportBusy() )
        {
            // 표지 앞의 사본 쓰기가 일으킨 원본 임포트가 워커에서 돈다. 임포트가 끝나기 전에 시작하면 시나리오가 낡은 결과(옛 DDS · 메시)를 읽는다.
            const MonotonicNanoseconds now = MonotonicClock::now();
            if ( _fenceImportDeadline.has_value() == false )
                _fenceImportDeadline = now + Internal::kFenceImportTimeout;
            if ( now < *_fenceImportDeadline )
                return true;
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportDidNot", "[ContentWatchFence] the asset import did not finish within %# ms - the scenario starts anyway", Internal::kFenceImportTimeout.toMilliseconds() );
        }
        _fenceImportDeadline.reset();
        (void)FileUtil::removeFile( markerPath ); // 표지는 한 번 쓰고 지운다 — 못 지워도 다음 울타리가 덮어쓴다
        _bFenceWaiting     = SW_FALSE;
        _fencePrepareCount = _fenceArmedCount;
        return false;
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

    void AssetHotReloadSubsystem::routeChangedFile( string relPath )
    {
        // 워커 임포터의 원본(모델 · 텍스처 · 높이장 원본)은 임포트 잡이 임포트한다 — 에디터 스레드에서 동기로 돌지 않는다.
        const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( relPath );
        if ( route._pfnImportBatch != nullptr )
        {
            requestSourceImport( relPath, route._pfnImportBatch );
            return;
        }

        // 임포트가 도는 동안 그 밖의 파일은 미룬다 — 임포트 결과는 여러 파일이라, 쓰는 도중에 읽으면 반쯤 쓴 DDS 나 옆 폴더가 비어 있는 메시를 읽는다.
        if ( isImportBusy() )
        {
            if ( _uniqueSetDeferredFile.insert( relPath ).second )
                _listDeferredFile.push_back( std::move( relPath ) );
            return;
        }
        handleChangedFile( relPath );
    }

    void AssetHotReloadSubsystem::handleChangedFile( const string& relativePath )
    {
        if ( isAlreadyApplied( relativePath ) )
            return;                                                                    // 에디터가 저장하며 이미 반영했다(`applySavedAsset`) — 같은 저장의 늦은 사건이다
        _mapAppliedContentHash.erase( PathText::normalizePath( relativePath ).str() ); // 저장 뒤 바깥에서 또 바뀌었다. 기억을 지워 다음 같은 내용도 반영한다
        applyChangedFile( relativePath );
    }

    void AssetHotReloadSubsystem::applyChangedFile( const string& relativePath )
    {
        // 사건을 꺼낸 때 파일이 이미 없으면(이름을 바꾸고 지운 사본 폴더의 늦은 "바뀜" 사건) 다시 읽을 내용이 없다 — 지운 사건이다.
        // 캐시의 다시 읽기는 파일을 디스크에서 읽어 `File.NotFound` 를 남겼다(시나리오 `assetmanage` 다음 단계에서 났다). 캐시가 든 파일만 디스크에 묻는다(묶음 수천 개에 stat 수천 번을 하지 않는다).
        const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( relativePath );
        const bool             bHeld = isHeldInCaches( route, AssetHotReloadSubsystemInternal::toAssetID( relativePath ) );
        if ( bHeld && FileUtil::exists( AssetPaths::joinContentPath( editor::getSubsystem<AssetPaths>().getRootFolderPath(), relativePath ) ) == false )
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
        // 문서 경로는 에셋 id 이거나 디스크 절대 경로(시나리오의 `Saved/Automation/` 임시 문서)다 — 디스크 경로를 에셋 id 변환에 넘기면 오류(`AssetPaths.WriteNotAssetID`)다.
        if ( AbsolutePath::isStrictAbsolute( assetID ) )
        {
            (void)reloadChangedAsset( AssetID{ assetID } );
            return;
        }
        const optional<DiskPath> diskPath     = editor::getSubsystem<AssetPaths>().toDiskPath( assetID );
        const string             relativePath = diskPath.has_value() ? AssetHotReloadSubsystemInternal::makeTreePath( diskPath->str() ) : string{};
        if ( relativePath.empty() )
        {
            // 트리(콘텐츠 루트 · 작업 도메인 · 원본 도메인) 밖(시나리오의 `Saved/Automation/` 임시 문서 · 그 밖의 붙인 디스크 도메인)은 감시도 색인도 없다 — 그 캐시만 다시 읽는다(예전 패널의 저장 뒤 리로드와 같다).
            (void)reloadChangedAsset( AssetID{ assetID } );
            return;
        }
        const expected<uint64> contentHash = ContentHash::computeFile( *diskPath );
        if ( contentHash.has_value() ) // 읽지 못하면 적용 기록을 두지 않는다 — 감시가 알리는 다음 변경을 다시 적용한다
            _mapAppliedContentHash[PathText::normalizePath( relativePath ).str()] = *contentHash;
        applyChangedFile( relativePath );
    }

    bool AssetHotReloadSubsystem::isAlreadyApplied( const string& relativePath ) const
    {
        const auto itApplied = _mapAppliedContentHash.find( PathText::normalizePath( relativePath ).str() );
        if ( itApplied == _mapAppliedContentHash.end() )
            return false;
        const expected<uint64> contentHash = ContentHash::computeFile( AssetPaths::joinContentPath( editor::getSubsystem<AssetPaths>().getRootFolderPath(), relativePath ) );
        return contentHash.has_value() && *contentHash == itApplied->second; // 읽지 못한 파일은 적용했다고 보지 않는다
    }

    void AssetHotReloadSubsystem::reloadDependents( const string& relativePath )
    {
        const string            assetID = PathText::normalizePath( relativePath ).str();
        const EditorAssetIndex& index   = _pReferenceTracker->getIndex();
        if ( index.isReady() == false )
        {
            SW_LOG_INFO_ID( "AssetHotReloadSubsystem.CascadeIndexNotReady", "Reference index is still scanning - assets that inline %# are not reloaded for this change", assetID.c_str() );
            return;
        }
        vector<string> listDependent;
        if ( index.planDependents( assetID, &AssetHotReloadSubsystem::shouldInlineReferences, listDependent ) == false )
            return; // 순환 — 계획이 오류를 남겼다
        // 로드된 참조자가 없으면 연쇄할 것이 없다 — 이 파일은 열지 않고 색인은 워커 읽기가 맞춘다(묶음 수천 개에도 에디터 스레드에서 파일을 읽지 않는다).
        const bool bAnyHeld = std::any_of( listDependent.begin(), listDependent.end(), []( const string& dependentID )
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
        AssetManager* pAssetManager = findSubsystem<AssetManager>();
        if ( route._pCacheKindName == nullptr || pAssetManager == nullptr )
            return false;
        if ( route._pCacheKindName[0] != '\0' )
        {
            const AssetCacheBase* pCache = pAssetManager->findAssetCache( route._pCacheKindName );
            return pCache != nullptr && pCache->isCached( assetID.view() );
        }
        for ( AssetCacheBase* pCache : pAssetManager->getAllAssetCache() )
        {
            if ( pAssetManager->findReloadFunction( pCache ) != nullptr && pCache->isCached( assetID.view() ) )
                return true;
        }
        return false;
    }

    void AssetHotReloadSubsystem::requestSourceImport( string_view relativePath, AssetSourceBatchImporterFunc pfnImport )
    {
        const string path = PathText::normalizeSeparators( relativePath );
        // 같은 원본인지는 구분자를 맞추고 대소문자를 무시한 키로 해시 집합에서 본다. 체크아웃 한 번에 원본이 수천 개 올라오므로 목록을 훑으면 O(N^2) 이다.
        const string key = StringUtil::toLower( path.c_str() );

        // 같은 원본을 지금 임포트하는 중이면 그 잡이 읽은 내용은 낡았다 — 다음 원본 전에 멈추게 하고 이 원본은 아래에서 다시 올린다.
        // (진행 중인 원본 하나는 끝까지 간다. 그 결과 파일은 임포트가 모두 끝날 때까지 읽히지 않는다 — `onAssetFileChanged` 의 미룸.)
        if ( _bImportInFlight && ContainerUtil::contains( _uniqueSetRunningImportKey, key ) )
            _pImportJob->cancel();
        if ( _uniqueSetQueuedImportKey.insert( key ).second )
            _listQueuedImport.push_back( ImportRequest{ path, pfnImport } );
    }

    void AssetHotReloadSubsystem::pollImportJob()
    {
        EditorAssetImportResult result{};
        const EditorJobPoll     poll = _pImportJob->take( result );
        if ( poll == EditorJobPoll::Running )
            return;
        if ( poll == EditorJobPoll::Ready )
        {
            finishImport( result );
        }
        else if ( _bImportInFlight )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportJobLost", "Asset import job lost its result - dropping the %# running source(s)", _listRunningImport.size() );
            _listRunningImport.clear();
            _uniqueSetRunningImportKey.clear();
            _bImportInFlight = SW_FALSE;
        }

        if ( _listQueuedImport.empty() == false )
            startQueuedImport();
        else if ( _bImportInFlight == false )
            flushDeferredFiles();
    }

    void AssetHotReloadSubsystem::startQueuedImport()
    {
        vector<EditorAssetImportItem> listItem;
        listItem.reserve( _listQueuedImport.size() );
        for ( const ImportRequest& request : _listQueuedImport )
        {
            listItem.push_back( EditorAssetImportItem{ request._relativePath, request._pfnImport } );
        }
        const size_t sourceCount = listItem.size();
        // 경로 상태 · 작업 시스템은 여기(에디터 스레드)서 찾아 워커에 넘긴다 — 워커는 에디터 서비스 범위를 읽지 않는다.
        if ( _pImportJob->request( std::move( listItem ), editor::getSubsystem<AssetPaths>(), editor::findSubsystem<TaskSubsystem>() ) == false )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.AssetImportJobStill", "Asset import job is still running - %# source(s) wait for the next frame", sourceCount );
            return;
        }
        _listRunningImport = std::move( _listQueuedImport );
        _listQueuedImport.clear();
        _uniqueSetRunningImportKey = std::move( _uniqueSetQueuedImportKey );
        _uniqueSetQueuedImportKey.clear();
        _bImportInFlight = SW_TRUE;
        SW_LOG_INFO_ID( "AssetHotReloadSubsystem.AssetImportStartedChanged", "Asset import started: %# changed source(s)", sourceCount );
    }

    void AssetHotReloadSubsystem::finishImport( EditorAssetImportResult& result )
    {
        _bImportInFlight = SW_FALSE;
        size_t skippedCount{ 0 };
        for ( size_t index = 0; index < result._listItem.size(); ++index )
        {
            const EditorAssetImportItemResult& itemResult = result._listItem[index];
            if ( itemResult._bRan == false )
            {
                // 취소로 건너뛴 원본 — 다시 올린다(그 사이 같은 원본이 또 올라왔으면 합쳐진다).
                ++skippedCount;
                if ( index < _listRunningImport.size() )
                    requestSourceImport( _listRunningImport[index]._relativePath, _listRunningImport[index]._pfnImport );
                continue;
            }
            if ( index < _listRunningImport.size() && _listRunningImport[index]._pfnImport == nullptr )
                continue; // 바뀐 입력(역참조만 찾았다)은 원본 임포트로 세지 않는다
            ++_finishedImportCount;
            // 손 에셋을 덮게 되어 멈춘 원본 — 사람이 있는 실행이면 확인 창이 묻는다. 자동 실행은 잡이 남긴 오류 로그가 실패 보고다.
            const bool bAskOverwrite = itemResult._listOverwriteTarget.empty() == false && index < _listRunningImport.size() && getSubsystem<CommandLine>().isAutomatedRun() == false &&
                                       VectorUtil::findBy<&OverwriteQuestion::_relativePath>( _listOverwriteQuestion, itemResult._relativePath ) == nullptr;
            if ( bAskOverwrite )
                _listOverwriteQuestion.push_back( OverwriteQuestion{ itemResult._relativePath, _listRunningImport[index]._pfnImport, itemResult._listOverwriteTarget } );
            if ( itemResult._bHandled == false )
            {
                // 임포터가 원본으로 보지 않은 파일 — 옛 길처럼 캐시가 다시 읽는다. 표가 임포터를 달아 둔 파일에서만 일어난다.
                const AssetReloadRoute route = EditorAssetTypeRegistry::findReloadRoute( itemResult._relativePath );
                if ( reloadCaches( route, AssetHotReloadSubsystemInternal::toAssetID( itemResult._relativePath ) ) == ReloadResult::Failed )
                    SW_LOG_WARNING_ID( "AssetHotReloadSubsystem.HotReloadSkippedRunning", "Hot reload skipped %# - the running scene keeps the previous content", itemResult._relativePath.c_str() );
            }
        }
        SW_LOG_INFO_ID( "AssetHotReloadSubsystem.AssetImportFinishedSource", "Asset import finished: %# source(s)%#", result._listItem.size() - skippedCount, result._bCanceled ? " (canceled; the rest runs again)" : "" );
        _listRunningImport.clear();
        _uniqueSetRunningImportKey.clear();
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
        vector<OverwriteQuestion> listQuestion = std::move( _listOverwriteQuestion );
        _listOverwriteQuestion.clear();
        for ( const OverwriteQuestion& question : listQuestion )
        {
            if ( bOverwrite == false )
            {
                SW_LOG_INFO_ID( "AssetHotReloadSubsystem.OverwriteDeclined", "Kept %# file(s) - '%#' stays unimported", question._listTarget.size(), question._relativePath.c_str() );
                continue;
            }
            // 지우지 못한 파일이 남으면 다시 거절된다 — 까닭은 지우기가 오류로 남겼다.
            if ( AssetImportDigestUtil::removeOverwriteTargets( question._listTarget ) )
                requestSourceImport( question._relativePath, question._pfnImport );
        }
    }

    void AssetHotReloadSubsystem::appendQuestionPaths( const vector<OverwriteQuestion>& listQuestion, vector<string>& inoutListPath )
    {
        for ( const OverwriteQuestion& question : listQuestion )
        {
            VectorUtil::addUnique( inoutListPath, question._relativePath );
        }
    }

    void AssetHotReloadSubsystem::flushDeferredFiles()
    {
        if ( _listDeferredFile.empty() )
            return;
        vector<string> listFile = std::move( _listDeferredFile );
        _listDeferredFile.clear();
        _uniqueSetDeferredFile.clear();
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
        if ( route._pfnImportSource != nullptr )
        {
            // 소스를 임포트하는 종류는 임포트하는 것이 리로드다 — 임포트된 결과의 쓰기가 다음 감시 이벤트로 온다(그 결과를 읽는 캐시가 없어도 임포트는 한다).
            if ( route._pfnImportSource( editor::getSubsystem<AssetPaths>(), relativePath ) )
            {
                if ( HotReloadTrackerSubsystem* const pTracker = findSubsystem<HotReloadTrackerSubsystem>() )
                    pTracker->record( HotReloadKind::Asset, relativePath, ReloadResult::Reloaded );
                return ReloadResult::Reloaded;
            }
        }
        return reloadCaches( route, assetID );
    }

    ReloadResult AssetHotReloadSubsystem::reloadCaches( const AssetReloadRoute& route, const AssetID& assetID )
    {
        const string_view  relativePath = assetID.view();
        const utf8*        pReason      = "";
        const Stopwatch    stopwatch;
        const ReloadResult result  = reloadCacheEntries( route, assetID, pReason );
        const Duration     elapsed = stopwatch.getElapsed();
        if ( result == ReloadResult::Reloaded )
        {
            Scene*             pScene   = getActiveScene();
            GameObjectManager* pObjects = ( pScene != nullptr ) ? pScene->getObjectManager() : nullptr;
            if ( pObjects != nullptr )
                (void)notifyAssetUsers( *pObjects, relativePath );
            // 미리보기 씬(프리팹 · 머티리얼 · 캐릭터 창)도 같은 에셋을 쓴다 — 빼면 게임 뷰는 새것, 열린 편집기는 옛것을 보인다.
            SceneSubsystem* const pSceneManager = findSubsystem<SceneSubsystem>();
            uint32                previewUsers  = 0;
            if ( pSceneManager != nullptr )
            {
                for ( const PreviewSceneEntry& preview : pSceneManager->getPreviewScenes() )
                {
                    GameObjectManager* const pPreviewObjects = preview._scene->getObjectManager();
                    if ( pPreviewObjects != nullptr )
                        previewUsers += notifyAssetUsers( *pPreviewObjects, relativePath );
                }
            }
            if ( previewUsers > 0 )
                SW_LOG_INFO_ID( "AssetHotReloadSubsystem.PreviewUsersNotified", "%# preview component(s) use the reloaded '%#'", previewUsers, relativePath );
        }
        // 결과를 적는 한 곳 — 실패(캐시가 파일을 읽지 못해 이전 판으로 돈다)도 여기서 적는다. NotTracked 는 집계가 버린다.
        if ( HotReloadTrackerSubsystem* const pTracker = findSubsystem<HotReloadTrackerSubsystem>() )
        {
            pTracker->record( HotReloadKind::Asset, relativePath, result, pReason );
            if ( result != ReloadResult::NotTracked )
                pTracker->recordElapsed( HotReloadKind::Asset, elapsed ); // 캐시 다시 읽기만 — 사용자 알림(onPropertyChanged)은 뺀다
        }
        return result;
    }

    ReloadResult AssetHotReloadSubsystem::reloadCacheEntries( const AssetReloadRoute& route, const AssetID& assetID, const utf8*& outReason )
    {
        const string_view relativePath = assetID.view();
        if ( route._pCacheKindName == nullptr )
            return ReloadResult::NotTracked;

        // 에디터는 `EngineServices.h` 를 볼 수 없다(모듈 경계). 호스트가 넘겨준 서비스를 쓴다. 에셋 관리자가 없는 실행(헤드리스 도구)은 가진 캐시가 없다.
        AssetManager* pAssetManager = findSubsystem<AssetManager>();
        if ( pAssetManager == nullptr )
            return ReloadResult::NotTracked;
        const utf8* const kCacheFailedReason = "the asset cache could not read the file - the previous version runs";
        if ( route._pCacheKindName[0] == '\0' )
        {
            // 모듈이 로드한 캐시 — 이름 대신 그 경로를 가진 캐시가 다시 읽는다. 아무도 읽지 않은 파일이면 할 일이 없다(다음에 읽는 쪽이 새 내용을 읽는다).
            const ReloadResult result = reloadInCachesHolding( *pAssetManager, assetID );
            if ( result == ReloadResult::Failed )
                outReason = kCacheFailedReason;
            return result;
        }
        AssetCacheBase* pCache = pAssetManager->findAssetCache( route._pCacheKindName );
        if ( pCache == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.HotReloadNoAsset", "Hot reload: no asset cache '%#' is registered for %#", route._pCacheKindName, relativePath );
            outReason = "no asset cache is registered for its kind";
            return ReloadResult::Failed;
        }
        const AssetCacheReloadFunction pReload = pAssetManager->findReloadFunction( pCache );
        if ( pReload == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetHotReloadSubsystem.HotReloadAssetCache", "Hot reload: asset cache '%#' has no reload function (registered without getAssetCacheReloadFunction) - %# is not reloaded", route._pCacheKindName, relativePath );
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

    ReloadResult AssetHotReloadSubsystem::reloadInCachesHolding( AssetManager& assetManager, const AssetID& assetID )
    {
        const string_view relativePath = assetID.view();
        bool              bReloaded{ false };
        bool              bFailed{ false };
        for ( AssetCacheBase* pCache : assetManager.getAllAssetCache() )
        {
            const AssetCacheReloadFunction pReload = assetManager.findReloadFunction( pCache );
            if ( pReload == nullptr || pCache->isCached( relativePath ) == false )
                continue;
            SW_LOG_INFO_ID( "AssetHotReloadSubsystem.HotReloadingAsset2", "Hot-Reloading asset: %# (%#)", relativePath, pCache->getAssetKindName() );
            const ReloadResult result = pReload( *pCache, assetID );
            bReloaded                 = bReloaded || result == ReloadResult::Reloaded;
            bFailed                   = bFailed || result == ReloadResult::Failed;
        }
        if ( bFailed )
            return ReloadResult::Failed;
        return bReloaded ? ReloadResult::Reloaded : ReloadResult::NotTracked;
    }

    uint32 AssetHotReloadSubsystem::notifyAssetUsers( GameObjectManager& objects, string_view relativePath )
    {
        const string reloaded = PathText::normalizeSeparators( relativePath );
        uint32       notified = 0;
        objects.forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&reloaded, &notified]( GameObject* pObject )
        {
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                    continue;
                ComponentAssetPathUtil::forEachAssetPath( *pComponent, SW_DELEGATE_LAMBDA( AssetPathVisitor, [pComponent, &reloaded, &notified]( const AssetPathValue& value )
                {
                    const string_view path = value.getPath();
                    if ( path.empty() || StringUtil::equals( PathText::normalizeSeparators( path ), reloaded, TextCase::IgnoreCase ) == false )
                        return;
                    pComponent->onPropertyChanged( value._pTopProperty->_name ); // 중첩 구조체 안의 경로면 그것을 품은 맨 위 칸으로 알린다
                    ++notified;
                } ) );
            }
        } );
        return notified;
    }
} // namespace sw::editor

namespace sw::editor
{
    // 사본을 감시가 알리기 전에 시나리오가 콘텐츠 색인을 읽으면 낡은 색인이 맞다고 보인다 — 시작 전에 표지 사건으로 한 번 기다린다(ContentBrowserWatchAndScan CW1).
    SW_AUTOMATION_BLOCKER( contentWatchFence, "ContentWatchFence", &AssetHotReloadSubsystemInternal::readFenceReadiness, Start );

    // 원본 임포트는 워커에서 돈다 — 시나리오가 원본을 쓴 뒤 결과를 읽으려면 임포트가 끝난 것을 알아야 한다. `Busy` 는 0 이 될 때까지, `FinishedCount` 는 시작 값보다 커질 때까지 기다린다.
    SW_AUTOMATION_WALL_WATCH( editorAssetImportBusy, "Editor.AssetImportBusy", "1 while a changed source (model, texture, heightfield) is being imported or waits for the import",
                              &AssetHotReloadSubsystemInternal::readImportBusy, &AssetHotReloadSubsystemInternal::readImportActivity, Simulation );
    // 활동 수 없음: 기다리는 값이 끝난 수 그 자체다 — 임포터는 워커에서 원본 하나를 한 번에 돌아 그 사이의 진척을 내지 않는다.
    SW_AUTOMATION_WALL_WATCH( editorAssetImportFinishedCount, "Editor.AssetImportFinishedCount", "Changed sources whose import finished (success or failure) in this editor session",
                              &AssetHotReloadSubsystemInternal::readImportFinishedCount, nullptr, Simulation );
    // 연쇄 리로드는 파일 감시가 부모 저장을 알린 뒤에 돈다 — 감시는 바깥 일(OS 파일 감시)이라 벽시계로 기다린다(`SW_AUTOMATION_WALL_WATCH`).
    // 활동 수 없음: OS 파일 감시 알림 하나를 기다린다 — 알림 앞에 셀 진척이 없다.
    SW_AUTOMATION_WALL_WATCH( editorAssetCascadeReloadCount, "Editor.AssetCascadeReloadCount", "Assets reloaded because an asset they inline at load (a _base parent) changed",
                              &AssetHotReloadSubsystemInternal::readCascadeReloadCount, nullptr, Simulation );
} // namespace sw::editor
