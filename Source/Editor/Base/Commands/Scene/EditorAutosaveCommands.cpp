#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorAutosaveCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/File/FileSession.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Asset/ModelImport/ModelImportUtil.h"
#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorSceneFileCommands.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Base/PathRemovalType.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @brief 자동 저장 — 씬 사본의 주기와 남길 세대 수입니다(`EditorAutosaveCommands`). 사본은 원본을 덮지 않고 에디터 상태 폴더에만 쓴다.
     * @details 언리얼 Loading & Saving 의 Auto Save(기본 10 분)보다 짧게 둔다 — 잃어도 되는 일의 상한을 5 분으로 정했다. 세대는 무제한으로 두지 않는다.
     */
    REFLECT()
    struct EditorAutosavePreferences
    {
        REFLECT_BODY();

        PROPERTY( Min = 30.0, Max = 3600.0, Tooltip = "Seconds between autosave copies", Units = s )
        Duration _interval{ Duration::fromSeconds( 300 ) };
        PROPERTY( Tooltip = "Write a copy of the scene you are editing every interval while it has unsaved changes (the original file is never overwritten)" )
        bool _bEnabled{ true };

        PROPERTY( Min = 1, Max = 20, Tooltip = "Copies kept per scene - the oldest is removed when a new one is written" )
        uint32 _keepGenerations{ 3 };
    };

    /** @brief 세션 하나의 자동 저장 상태입니다(게임 단계와 UI 가 메인 스레드에서 쓴다). 몸통이 문서 사본 형식을 써 이 파일에 둔다. */
    struct EditorAutosaveState
    {
        vector<EditorAutosaveCommands::Entry> _listRecoverable{};
        vector<EditorDocumentAutosaveEntry>   _listRecoverableDocument{}; ///< 문서 패널의 복구 후보(감사 E-1)
        string                                _pendingDocumentPath{};     ///< 복원을 청한 문서(그 문서 패널이 읽으면 사본 글을 적용한다)
        string                                _pendingDocumentText{};     ///< 그 사본 글
        uint32                                _restoredDocumentCount{ 0 };
        Stopwatch                             _sinceSnapshot{};
        AbsolutePath                          _sessionFolder{};         ///< 이 세션의 폴더(`Autosave/<파일 세션 id>`). 비면 세션을 열지 못했다 — 사본을 쓰지 않는다
        string                                _requestedSnapshotID{};   ///< UI 가 복원을 요청한 사본의 id(`requestRestore`). 게임 단계(`tick`)가 연다
        string                                _pendingSnapshotID{};     ///< 복원으로 연 사본의 id(`normalizeAssetID`). 활성 씬이 이 id 로 열리면 소스를 돌린다
        AbsolutePath                          _pendingSlotFolder{};     ///< 그 사본의 씬 칸 폴더. 다 열리면 지운다(씬이 dirty 로 메모리에 있고 다음 사본은 이 세션 폴더에 간다)
        string                                _pendingSourceID{};       ///< 그 원래 id. 비면 새 씬(원본 없음)이다
        uint64                                _pendingGeneration{ 0 };  ///< 복원을 청한 때의 씬 세대
        uint32                                _snapshotEditSerial{ 0 }; ///< 지난 사본 때의 편집 번호(`EditorSceneSessionSubsystem::getSceneEditSerial`)
        uint32                                _writtenCount{ 0 };
        uint32                                _restoredCount{ 0 };
        bool                                  _bSessionBegun{ false };
        bool                                  _bMounted{ false };
    };

    namespace
    {
        struct EditorAutosaveCommandsInternal
        {
            static constexpr const utf8* kFolderName  = "Autosave";
            static constexpr string_view kSceneSuffix = SceneDocument::kAssetType.findCanonicalSourceSuffix(); ///< 사본은 씬 저작본 이름이다(복원이 씬으로 연다)

            /** @brief 사본 폴더를 붙이는 디스크 도메인 이름입니다(`<도메인>/<세션>/<씬 칸>/<세대>.scene.xml`). */
            static string_view getDomain() { return AssetPaths::getDomainName( AssetDomainRole::Autosave ); }

            static EditorAutosaveState& getState() { return editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().getState(); }
            /** @brief 자동 저장 상태입니다. 서브시스템이 없는 호스트(문서 패널 테스트 · 편집기를 켜지 않은 실행)면 nullptr 입니다. */
            static EditorAutosaveState* findState()
            {
                EditorAutosaveSubsystem* const pAutosave = editor::EditorSubsystem::findSubsystem<EditorAutosaveSubsystem>();
                return pAutosave != nullptr ? &pAutosave->getState() : nullptr;
            }

            /** @brief `<에디터 상태 폴더>/Autosave` 의 디스크 경로입니다. */
            static AbsolutePath getFolder() { return EditorPaths::resolveEditorStateFile( kFolderName ); }

            /** @brief 파일 세션 기록 @p recordPath 에 자동 저장 폴더 @p listFolder 를 한 줄에 하나씩 씁니다(`EditorAutosaveSession::kRecordFileName`). */
            [[nodiscard]] static bool writeSessionRecord( const AbsolutePath& recordPath, const vector<AbsolutePath>& listFolder )
            {
                string text;
                for ( const AbsolutePath& folder : listFolder )
                {
                    text.append( folder.str() ).append( 1, '\n' );
                }
                return FileUtil::writeFile( recordPath, text ).has_value();
            }

            /** @brief 폴더 안 사본의 세대 번호를 작은 것부터 모읍니다(`<세대>.scene.xml`). */
            static void collectGenerations( const AbsolutePath& slotFolder, vector<uint32>& outListGeneration )
            {
                outListGeneration.clear();
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( slotFolder, "", listFile, ScanDepth::TopOnly ) == false )
                    return; // 폴더가 아직 없다 — 사본이 없다
                for ( const AbsolutePath& file : listFile )
                {
                    const string name{ PathUtil::getFileNamePart( file.str() ) };
                    if ( StringUtil::endsWith( name, kSceneSuffix ) == false )
                        continue;
                    int32 generation = 0;
                    if ( StringUtil::parseInt( string_view( name ).substr( 0, name.size() - kSceneSuffix.size() ), generation ) && generation > 0 )
                        outListGeneration.push_back( static_cast<uint32>( generation ) );
                }
                VectorUtil::sort( outListGeneration );
            }

            static AbsolutePath makeSnapshotPath( const AbsolutePath& slotFolder, uint32 generation ) { return makeGenerationPath( slotFolder, generation, kSceneSuffix ); }
            static AbsolutePath makeMetaPath( const AbsolutePath& slotFolder, uint32 generation ) { return makeGenerationPath( slotFolder, generation, EditorAutosaveMeta::kFileSuffix ); }
            static AbsolutePath makeGenerationPath( const AbsolutePath& slotFolder, uint32 generation, string_view suffix )
            {
                string generationText;
                StringUtil::appendNumber( generationText, generation );
                return slotFolder.join( generationText ).appendSuffix( suffix );
            }

            /**
             * @brief 새 씬(원본 없음)의 사본 칸 이름 `untitled-<씬 세대>` 입니다 — 언리얼 Untitled 패키지 · 유니티 씬 백업처럼 저장 전 씬도 사본을 둔다.
             * @details 다른 칸(`makeSlotName`)은 `guid_` 로 시작하거나 `.scene.xml` 로 끝나 겹치지 않는다. 세대마다 칸이 달라 새 씬을 다시 만들면 앞 칸과 섞이지 않는다.
             */
            static string makeUntitledSlotName( uint64 sceneGeneration )
            {
                StringBuilder<constant::buffer::kMax64> nameBuilder;
                nameBuilder.appendFormat( "untitled-%#", sceneGeneration );
                return nameBuilder.toString();
            }

            /** @brief 세션 폴더 @p listSessionFolder 를 훑어 씬 칸마다 가장 새 사본 하나를 복구 후보로 만듭니다. 다른 프로젝트 · 바뀐 원본은 거절 이유를 단다. */
            static void scanRecoverableScenes( const vector<AbsolutePath>& listSessionFolder, vector<EditorAutosaveCommands::Entry>& outListEntry )
            {
                outListEntry.clear();
                vector<AbsolutePath> listSlot;
                for ( const AbsolutePath& sessionFolder : listSessionFolder )
                {
                    (void)FileUtil::collectFolders( sessionFolder, listSlot, ScanDepth::TopOnly ); // 붙여 모은다. 없는 폴더(그새 지운 세션)는 사본이 없다
                }
                const ComparableDiskPath projectKey = PathUtil::makeComparableDiskPath( ProcessRoots::get()._project.str() ); // 칸마다 견주는 고정 쪽은 한 번 접는다
                for ( const AbsolutePath& slotFolder : listSlot )
                {
                    vector<uint32> listGeneration;
                    collectGenerations( slotFolder, listGeneration );
                    if ( listGeneration.empty() )
                        continue;
                    const uint32 newest = listGeneration.back();
                    string       metaText;
                    if ( FileUtil::readTextFile( makeMetaPath( slotFolder, newest ), metaText ).has_value() == false )
                        continue; // 메타 없는 사본은 어디 것인지 모른다 — 복구하지 않는다
                    EditorAutosaveCommands::Entry entry{};
                    entry._snapshotAbs = makeSnapshotPath( slotFolder, newest );
                    StringBuilder<constant::buffer::kMax256> snapshotIDBuilder;
                    const string                             sessionName{ PathUtil::getFileNamePart( PathUtil::getFolderPart( slotFolder.str() ) ) };
                    snapshotIDBuilder.appendFormat( "%#/%#/%#/%#%#", getDomain(), sessionName, PathUtil::getFileNamePart( slotFolder.str() ), newest, kSceneSuffix );
                    entry._snapshotID                           = snapshotIDBuilder.toString();
                    const EditorAutosaveMeta meta               = EditorAutosaveMeta::read( metaText );
                    entry._sourceReference                      = meta._sourceReference;
                    const expected<AssetReferenceTarget> source = AssetIndex::readReferenceText( entry._sourceReference );
                    entry._sourceID                             = source.has_value() ? source->_path : entry._sourceReference;
                    entry._projectRoot                          = meta._projectRoot;
                    entry._generationCount                      = static_cast<uint32>( listGeneration.size() );
                    entry._savedTicks                           = meta._savedTicks;
                    entry._sourceContentHash                    = meta._sourceContentHash;
                    // 새 씬(원본 없음)은 견줄 원본이 없어 기록한 해시와 견준다(프로젝트만 본다).
                    const expected<uint64> currentHash = entry._sourceID.empty() ? expected<uint64>{ meta._sourceContentHash } : EditorAutosaveCommands::computeSourceHash( entry._sourceID );
                    entry._refusal                     = meta.findRefusal( projectKey, "scene", source.has_value(), currentHash );
                    outListEntry.push_back( std::move( entry ) );
                }
            }

            /**
             * @brief 세션을 엽니다 — 자기 폴더 · 주인 기록을 쓰고, 주인 파일 세션이 끝난 폴더를 넘겨받아 복구 후보로 모으고, 사본 루트를 도메인으로 붙인다.
             * @details 주인이 끝난 세션만 비정상 종료다. 살아 있는 다른 에디터의 폴더는 보지 않는다. 세션 id 는 프로세스의 파일 세션 id(`FileSession::getID`)라
             *          모듈 리로드 · 백엔드 교체로 다시 선 인스턴스는 같은 폴더를 잇고, 그 폴더는 복구가 아니다.
             */
            static void beginSession()
            {
                EditorAutosaveState& state = getState();
                state._bSessionBegun       = true;
                const AbsolutePath folder  = getFolder();
                if ( folder.empty() || FileUtil::ensureFolderExists( folder ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "EditorAutosaveCommands.NoFolder", "Autosave: the editor state folder is unknown or cannot be created - autosave is off for this session" );
                    return;
                }
                const EditorAutosaveSession session{ FileSession::get().getID() };
                const bool                  bResumed = FileUtil::isFolder( session.makeFolder( folder ) ); // 이 프로세스의 앞선 인스턴스가 만든 폴더다
                vector<AbsolutePath>        listRecoveredFolder;
                if ( session.open( folder, FileSession::getDefaultRoot(), listRecoveredFolder ) == false )
                {
                    SW_LOG_ERROR_ID( "EditorAutosaveCommands.SessionNotOpened", "Autosave: could not write the session folder or lock under '%#' - autosave is off for this session", folder.str() );
                    return;
                }
                state._sessionFolder = session.makeFolder( folder );
                if ( bResumed )
                    SW_LOG_INFO_ID( "EditorAutosaveCommands.SessionResumed", "Autosave: resumed session '%#' after a module reload", PathUtil::getFileNamePart( state._sessionFolder.str() ) );
                if ( listRecoveredFolder.empty() == false )
                {
                    scanRecoverableScenes( listRecoveredFolder, state._listRecoverable );
                    scanRecoverableDocuments( listRecoveredFolder, state._listRecoverableDocument );
                    // 리로드로 이었으면 같은 후보를 앞선 인스턴스가 이미 알렸다 — 창을 다시 열지 않는다
                    const bool bHasRecoverable = state._listRecoverable.empty() == false || state._listRecoverableDocument.empty() == false;
                    if ( bHasRecoverable && bResumed == false )
                    {
                        SW_LOG_WARNING_ID( "EditorAutosaveCommands.RecoveryOffered",
                                           "Autosave: the last editor session did not close - %# scene copy(ies) and %# document copy(ies) can be recovered (Window > Recovered Work)",
                                           state._listRecoverable.size(), state._listRecoverableDocument.size() );
                        editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenPanelByID( editorpanel::kRecoveredScene.getView() );
                    }
                }
                state._bMounted = editor::EditorSubsystem::getSubsystem<AssetPaths>().mountDiskDomain( getDomain(), folder ); // 거절하면 이유를 로그로 남긴다(복원만 막힌다)
            }

            /** @brief 세션 폴더들의 문서 사본을 복구 후보로 모읍니다(다른 프로젝트 · 바뀐 원본은 거절 이유를 단다). 원본 해시는 `EditorAutosaveCommands::computeDocumentSourceHash` 다. */
            static void scanRecoverableDocuments( const vector<AbsolutePath>& listSessionFolder, vector<EditorDocumentAutosaveEntry>& outListEntry )
            {
                EditorDocumentAutosaveEntry::scan( listSessionFolder, ProcessRoots::get()._project.str(), &EditorAutosaveCommands::computeDocumentSourceHash, outListEntry );
            }

            /** @brief 지금 씬의 사본 폴더에서 @p keepCount 를 넘는 오래된 세대를 지웁니다. */
            static void pruneGenerations( const AbsolutePath& slotFolder, uint32 keepCount )
            {
                vector<uint32> listGeneration;
                collectGenerations( slotFolder, listGeneration );
                while ( listGeneration.size() > keepCount )
                {
                    (void)FileUtil::tryRemoveFile( makeSnapshotPath( slotFolder, listGeneration.front() ) );
                    (void)FileUtil::tryRemoveFile( makeMetaPath( slotFolder, listGeneration.front() ) );
                    listGeneration.erase( listGeneration.begin() );
                }
            }

            /** @brief 지금 씬의 사본 하나를 씁니다. 원본이 없는 새 씬은 `untitled-<세대>` 칸에 쓴다. Play 중 · 저장이 막혔으면 쓰지 않는다. */
            static bool writeSnapshot()
            {
                Scene* pScene = editor::EditorSceneUtil::getActiveScene();
                if ( pScene == nullptr || EditorPlaySessionSubsystem::allowsSceneEdits() == false )
                    return false;
                const string sourceID = pScene->getSourcePath();
                if ( AssetPaths::isUnderDomain( sourceID, getDomain() ) )
                    return false; // 복원 중인 사본 자신이다
                EditorAutosaveState& state = getState();
                if ( state._sessionFolder.empty() )
                    return false; // 세션을 열지 못했다(이유는 beginSession 이 남겼다)
                // 간격은 성공이 아니라 시도에서 다시 센다. 실패에서 그대로 두면 다음 프레임마다 원본 해시를 읽고 씬 전체를 직렬화해 다시 진다(디스크가 찬 동안 매 프레임).
                state._sinceSnapshot.restart();
                const bool             bUntitled  = sourceID.empty();
                const string           slotName   = bUntitled ? makeUntitledSlotName( editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration() ) : EditorAutosaveCommands::makeSlotName( sourceID );
                const AbsolutePath     slotFolder = state._sessionFolder.join( slotName );
                const expected<uint64> sourceHash = bUntitled ? expected<uint64>{ uint64{ 0 } } : EditorAutosaveCommands::computeSourceHash( sourceID ); // 새 씬은 견줄 원본이 없다(메타 sourceHash=0)
                // 읽지 못했거나 사라진 원본은 견줄 기준이 없다 — 0 을 적으면 복구가 그 사본을 새 씬처럼 원본 위에 연다.
                const bool bSourceUnreadable = sourceHash.has_value() == false || ( bUntitled == false && *sourceHash == 0 );
                if ( bSourceUnreadable || FileUtil::ensureFolderExists( slotFolder ).has_value() == false )
                    return false;
                vector<uint32> listGeneration;
                collectGenerations( slotFolder, listGeneration );
                const uint32                 generation   = listGeneration.empty() ? 1u : listGeneration.back() + 1u;
                const optional<AbsolutePath> snapshotPath = AbsolutePath::tryMake( makeSnapshotPath( slotFolder, generation ).str() );
                if ( snapshotPath.has_value() == false || editor::EditorSubsystem::getSubsystem<SceneSubsystem>().saveActiveSceneCopy( *snapshotPath ) == false )
                {
                    SW_LOG_WARNING_ID( "EditorAutosaveCommands.CopyFailed", "Autosave: could not write a copy of '%#'", bUntitled ? slotName : sourceID );
                    return false;
                }
                const EditorAutosaveMeta meta{ AssetIndex::makeIndexedReferenceText( sourceID ), string(), string( ProcessRoots::get()._project.str() ), *sourceHash, FileUtil::getCurrentFileWriteTime() };
                if ( FileUtil::writeFile( makeMetaPath( slotFolder, generation ), meta.makeText() ).has_value() == false )
                {
                    (void)FileUtil::tryRemoveFile( *snapshotPath ); // 메타 없는 사본은 복구할 수 없다
                    return false;
                }
                pruneGenerations( slotFolder, EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorAutosavePreferences>()._keepGenerations );
                ++state._writtenCount;
                state._snapshotEditSerial = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().getSceneEditSerial();
                SW_LOG_INFO_ID( "EditorAutosaveCommands.Written", "Autosave: wrote copy %# of '%#'", generation, bUntitled ? slotName : sourceID );
                return true;
            }

            /**
             * @brief 씬이 바뀐 뒤 그것이 복원을 청한 사본이면 소스를 원래 id 로 돌리고 dirty 로 두고 후보에서 뺀다(원본은 사용자가 저장할 때만 바뀐다).
             * @details 복원은 `tryOpenScene` 을 거쳐 미저장 확인 뒤로 미뤄질 수 있다 — 취소하거나 다른 씬이 열리면 활성 씬이 사본이 아니니 소스를 건드리지 않고 청을 버린다.
             */
            static void finishPendingRestore()
            {
                EditorAutosaveState& state = getState();
                if ( state._pendingSnapshotID.empty() )
                    return;
                const SceneSubsystem& sceneManager = editor::EditorSubsystem::getSubsystem<SceneSubsystem>();
                if ( sceneManager.isTransitioning() || sceneManager.getSceneGeneration() == state._pendingGeneration )
                    return;
                Scene* pScene = editor::EditorSceneUtil::getActiveScene();
                if ( pScene != nullptr && pScene->getSourcePath() == state._pendingSnapshotID )
                {
                    pScene->setSourcePath( state._pendingSourceID );
                    editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().markSceneUnsaved();
                    ++state._restoredCount;
                    if ( FileUtil::isFolder( state._pendingSlotFolder ) )
                        (void)FileUtil::removeFolder( state._pendingSlotFolder ); // 씬이 메모리에 dirty 로 있다 — 남기면 리로드 · 다음 기동이 같은 사본을 또 묻는다
                    vector<EditorAutosaveCommands::Entry>& listEntry = state._listRecoverable;
                    VectorUtil::removeIf( listEntry, [&state]( const EditorAutosaveCommands::Entry& entry )
                    { return AssetPaths::normalizeAssetID( entry._snapshotID ) == state._pendingSnapshotID; } );
                    SW_LOG_INFO_ID( "EditorAutosaveCommands.Restored", "Autosave: restored '%#' from its copy - save to keep it",
                                    state._pendingSourceID.empty() ? string( "Untitled" ) : state._pendingSourceID );
                }
                else
                {
                    SW_LOG_INFO_ID( "EditorAutosaveCommands.RestoreAbandoned", "Autosave: the copy '%#' was not opened (cancelled or another scene opened) - it stays in Recovered Work",
                                    state._pendingSnapshotID );
                }
                state._pendingSnapshotID.clear();
                state._pendingSourceID.clear();
                state._pendingSlotFolder = {};
            }

            /**
             * @brief 후보 @p index 를 엽니다(게임 단계, `requestRestore` 가 남긴 요청). 씬 열기와 같은 입구라 Play 중이면 거절하고, 지금 씬이 dirty 면 미저장 확인 뒤로 미룬다.
             *        후보는 사본이 실제로 열린 뒤 뺀다(`finishPendingRestore`). 거절 · Play 중이면 false 입니다.
             */
            static bool restoreEntry( uint32 index )
            {
                EditorAutosaveState& state = getState();
                if ( index >= state._listRecoverable.size() )
                    return false;
                const EditorAutosaveCommands::Entry entry = state._listRecoverable[index];
                if ( entry._refusal.empty() == false )
                {
                    SW_LOG_WARNING_ID( "EditorAutosaveCommands.RestoreRefused", "Autosave: '%#' was not restored - %#", entry._sourceID, entry._refusal );
                    return false;
                }
                if ( state._bMounted == false )
                {
                    SW_LOG_ERROR_ID( "EditorAutosaveCommands.DomainNotMounted", "Autosave: the copy folder is not mounted as '%#' - '%#' cannot be opened", getDomain(),
                                     entry._sourceID );
                    return false;
                }
                const expected<AssetReferenceTarget> source = AssetIndex::readReferenceText( entry._sourceReference ); // 훑은 뒤 옮겼으면 지금 자리
                if ( source.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "EditorAutosaveCommands.RestoreRefused", "Autosave: '%#' was not restored - %#", entry._sourceID, "the original scene is gone" );
                    return false;
                }
                if ( EditorSceneFileCommands::tryOpenScene( entry._snapshotID ) == false )
                    return false; // 이유는 tryOpenScene 이 알렸다
                state._pendingSnapshotID = AssetPaths::normalizeAssetID( entry._snapshotID );
                state._pendingSourceID   = source->_path;
                state._pendingSlotFolder = entry._snapshotAbs.getParent();
                state._pendingGeneration = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
                return true;
            }

            /** @brief 게임 단계 — UI 가 요청한 복원을 엽니다. 그 사이 후보가 지워졌으면 알리고 버린다. */
            static void runRequestedRestore()
            {
                EditorAutosaveState& state = getState();
                if ( state._requestedSnapshotID.empty() )
                    return;
                const string snapshotID = state._requestedSnapshotID;
                state._requestedSnapshotID.clear();
                uint32 index = 0;
                if ( EditorAutosaveCommands::tryGetRecoverableIndex( state._listRecoverable, snapshotID, index ) == false )
                {
                    SW_LOG_WARNING_ID( "EditorAutosaveCommands.RestoreGone", "Autosave: the copy '%#' is no longer offered - nothing was restored", snapshotID );
                    return;
                }
                (void)restoreEntry( index ); // 거절 이유는 restoreEntry 가 알린다
            }

            /** @brief 게임 단계 — 활성 씬 사본 쓰기 · 복원 마무리는 씬을 읽고 바꾸므로 게임 스레드가 한다. */
            static void runGameStep( const EditorPlaySessionWriteKey& /*key*/ ) { EditorAutosaveCommandsInternal::update(); }

            static DevCommandResult runNow( const vector<string>& /*listArgument*/ )
            {
                return DevCommandReply::ok( EditorAutosaveCommandsInternal::writeSnapshotNow() ? "autosave copy written" : "no autosave copy (no saved scene, playing or nothing to write)" );
            }

            static DevCommandResult runRescan( const vector<string>& /*listArgument*/ )
            {
                return DevCommandReply::okFormat( "%# recoverable scene copy(ies)", EditorAutosaveCommandsInternal::refreshRecoverable() );
            }

            /** @brief 자동 저장 상태의 칸 @p TField 를 수로 씁니다(목록 칸은 항목 수). 서브시스템이 없는 실행에서는 값이 없습니다(감시 값 `Editor.Autosave*`). */
            template <auto TField>
            [[nodiscard]] static bool tryGetStateField( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorAutosaveState* pState = findState();
                if ( pState == nullptr )
                    return false;
                const auto& value = pState->*TField;
                if constexpr ( std::is_arithmetic_v<std::decay_t<decltype( value )>> )
                    outValue = static_cast<float64>( value );
                else
                    outValue = static_cast<float64>( value.size() );
                return true;
            }

            /** @brief 게임 단계가 프레임마다 부릅니다 — 첫 프레임에 세션을 열고(잠금 · 복구 후보), 복원이 끝난 씬의 소스를 돌리고, 요청된 복원을 열고, 주기가 되면 사본을 쓴다. */
            static void update()
            {
                EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
                if ( state._bSessionBegun == false )
                    EditorAutosaveCommandsInternal::beginSession();
                EditorAutosaveCommandsInternal::finishPendingRestore();
                EditorAutosaveCommandsInternal::runRequestedRestore();

                const EditorAutosavePreferences&   preferences  = EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorAutosavePreferences>();
                const EditorSceneSessionSubsystem& sceneSession = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>();
                const bool                         bChanged     = sceneSession.isSceneUnsaved() && sceneSession.getSceneEditSerial() != state._snapshotEditSerial;
                const bool                         bDue         = state._sinceSnapshot.getElapsed() >= preferences._interval;
                const bool                         bSnapshotDue = bChanged && bDue;
                if ( preferences._bEnabled && bSnapshotDue )
                    (void)EditorAutosaveCommandsInternal::writeSnapshot(); // 쓰지 못한 이유는 경고로 남는다(새 씬 · Play 중은 조용히 건너뛴다)
            }

            /** @brief 지금 씬의 사본을 바로 씁니다(주기 무시 — 개발 명령 `autosave.now`). 썼으면 true 입니다. */
            static bool writeSnapshotNow()
            {
                if ( EditorAutosaveCommandsInternal::getState()._bSessionBegun == false )
                    EditorAutosaveCommandsInternal::beginSession();
                return EditorAutosaveCommandsInternal::writeSnapshot();
            }

            /** @brief 지금 사본 폴더를 복구 후보로 다시 읽습니다(개발 명령 `autosave.rescan` — 비정상 종료 시나리오). 후보 수입니다. */
            static uint32 refreshRecoverable()
            {
                // 모든 세션 폴더(이 세션 것 포함)를 비정상 종료가 남긴 것처럼 읽는다 — 개발 명령 `autosave.rescan` 의 시나리오용
                vector<AbsolutePath> listSessionFolder;
                (void)FileUtil::collectFolders( EditorAutosaveCommandsInternal::getFolder(), listSessionFolder, ScanDepth::TopOnly ); // 폴더가 없으면 후보도 없다
                EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
                EditorAutosaveCommandsInternal::scanRecoverableScenes( listSessionFolder, state._listRecoverable );
                EditorAutosaveCommandsInternal::scanRecoverableDocuments( listSessionFolder, state._listRecoverableDocument );
                return static_cast<uint32>( state._listRecoverable.size() + state._listRecoverableDocument.size() );
            }

            /** @brief 사본 옆 메타 글(`key=value` 줄들)에서 @p key 의 값을 찾습니다. 없으면 빈 글입니다. 씬 사본 · 문서 사본 · 세션 주인 기록이 같은 모양이다. */
            static string findMetaValue( string_view metaText, string_view key )
            {
                for ( const string_view line : StringUtil::split( metaText, "\n" ) )
                {
                    const bool bKeyLine = line.size() > key.size() && line.substr( 0, key.size() ) == key && line[key.size()] == '=';
                    if ( bKeyLine )
                        return string( line.substr( key.size() + 1 ) );
                }
                return string();
            }
        };
    } // namespace

    static const EditorPreferencesAutoRegister<EditorAutosavePreferences> s_editorAutosavePreferences{ "autosave", "Editor/Autosave", 150, nullptr };
    // 명령 단계 뒤(이번 프레임의 씬 세션 처리 · 세대 동기화가 끝난 뒤)에 돈다
    SW_EDITOR_REGISTER( EditorGameStepRegistration, Autosave, { "autosave", EditorGameStepOrder::kAutosave }, &EditorAutosaveCommandsInternal::runGameStep );
    SW_DEV_COMMAND( AutosaveNow, "autosave.now", "autosave.now", "Write an autosave copy of the open scene now (ignores the interval)", &EditorAutosaveCommandsInternal::runNow );
    SW_DEV_COMMAND( AutosaveRescan, "autosave.rescan", "autosave.rescan",
                    "Treat the autosave copies on disk as left by a crashed session and offer them for recovery (Window > Recovered Work)", &EditorAutosaveCommandsInternal::runRescan );
    SW_AUTOMATION_WATCH( editorAutosaveSnapshotCount, "Editor.AutosaveSnapshotCount", "Autosave copies written this session",
                         &EditorAutosaveCommandsInternal::tryGetStateField<&EditorAutosaveState::_writtenCount>, Simulation );
    SW_AUTOMATION_WATCH( editorAutosaveRecoverableCount, "Editor.AutosaveRecoverableCount", "Scene copies offered for recovery (left by a session that did not close)",
                         &EditorAutosaveCommandsInternal::tryGetStateField<&EditorAutosaveState::_listRecoverable>, Simulation );
    SW_AUTOMATION_WATCH( editorAutosaveDocumentRecoverableCount, "Editor.AutosaveDocumentRecoverableCount", "Document copies offered for recovery (left by a session that did not close)",
                         &EditorAutosaveCommandsInternal::tryGetStateField<&EditorAutosaveState::_listRecoverableDocument>, Simulation );
    SW_AUTOMATION_WATCH( editorAutosaveDocumentRestoredCount, "Editor.AutosaveDocumentRestoredCount", "Document copies restored this session",
                         &EditorAutosaveCommandsInternal::tryGetStateField<&EditorAutosaveState::_restoredDocumentCount>, Simulation );
    SW_AUTOMATION_WATCH( editorAutosaveRestoredCount, "Editor.AutosaveRestoredCount", "Autosave copies restored this session",
                         &EditorAutosaveCommandsInternal::tryGetStateField<&EditorAutosaveState::_restoredCount>, Simulation );

    EditorAutosaveSubsystem::EditorAutosaveSubsystem()
        : _pState{ make_unique<EditorAutosaveState>() }
    {
    }

    EditorAutosaveSubsystem::~EditorAutosaveSubsystem() = default;

    void EditorAutosaveSubsystem::resetToFreshEditor()
    {
        *_pState = EditorAutosaveState{};
    }

    void EditorAutosaveCommands::endSession( const EditorAutosaveSessionEnd reason )
    {
        // `EditorAutosaveSubsystem` 은 이미 내려갔다(에디터 범위가 먼저 내려간다) — 상태를 읽지 않고 주인 기록의 파일 세션 id 로 자기 폴더를 찾는다.
        const AbsolutePath folder = EditorAutosaveCommandsInternal::getFolder();
        // 리로드 · 교체는 같은 프로세스라 다음 인스턴스가 같은 폴더에 이어 쓴다. 편집기 종료만 지운다:
        // 저장하지 않은 일은 종료 확인에서 사용자가 이미 골랐다(언리얼 FPackageAutoSaver 도 정상 종료 뒤에는 복원 파일을 묻지 않는다).
        if ( reason == EditorAutosaveSessionEnd::EditorExit && folder.empty() == false )
            EditorAutosaveSession{ FileSession::get().getID() }.removeOwned( folder, FileSession::getDefaultRoot() );
        AssetPaths*       pAssetPaths = editor::EditorSubsystem::findSubsystem<AssetPaths>();
        const string_view domain      = EditorAutosaveCommandsInternal::getDomain();
        if ( pAssetPaths != nullptr && pAssetPaths->isMountedDiskDomainID( AssetPaths::makeAssetID( domain, "session" ) ) )
            (void)pAssetPaths->unmountDiskDomain( domain );
    }

    void EditorAutosaveCommands::onSceneSaved( string_view sourceID )
    {
        EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
        if ( state._sessionFolder.empty() || sourceID.empty() )
            return;
        // 새 씬을 처음 저장했으면 저장 전 칸(`untitled-<세대>`)도 지운다 — 씬 세대는 저장으로 바뀌지 않는다
        const string arrSlotName[] = { makeSlotName( sourceID ), EditorAutosaveCommandsInternal::makeUntitledSlotName( editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration() ) };
        for ( const string& slotName : arrSlotName )
        {
            const AbsolutePath slotFolder     = state._sessionFolder.join( slotName );
            const bool         bPendingFolder = state._pendingSnapshotID.empty() == false && slotFolder.isSamePath( state._pendingSlotFolder );
            if ( bPendingFolder == false && FileUtil::isFolder( slotFolder ) )
                (void)FileUtil::removeFolder( slotFolder );
        }
        // 이미 저장한 씬은 복구 후보에서도 빼고 그 사본(넘겨받은 세션의 것)도 지운다 — 저장한 원본이 사본보다 새것이다
        vector<Entry>& listEntry = state._listRecoverable;
        // 단, 복원을 청한 사본은 남긴다 — dirty 원본에서 복원을 누르고 미저장 확인에서 Save 를 고르면 원본 저장이 먼저 와서, 지우면 곧 열 사본이 없어 씬 읽기가 졌다(감사 E-1).
        // 그 사본은 열린 뒤 `finishPendingRestore` 가 지운다 — 사용자가 고른 것은 사본으로 돌아가는 일이다.
        const ComparableDiskPath pendingSlotKey = state._pendingSnapshotID.empty() ? ComparableDiskPath{} : PathUtil::makeComparableDiskPath( state._pendingSlotFolder.str() );
        const auto               isPendingCopy  = [&pendingSlotKey]( const Entry& entry )
        { return pendingSlotKey.empty() == false && PathUtil::isSameDiskPath( pendingSlotKey, PathUtil::getFolderPart( entry._snapshotAbs.str() ) ); };
        const auto isCopyOfSaved = [&arrSlotName]( const Entry& entry ) // 칸 이름이 씬의 정체다 — 훑은 뒤 옮긴 씬도 맞는다
        { return PathUtil::getFileNamePart( entry._snapshotAbs.getParent().str() ) == arrSlotName[0]; };
        for ( const Entry& entry : listEntry )
        {
            const AbsolutePath entrySlotFolder = entry._snapshotAbs.getParent();
            const bool         bSavedCopy      = isCopyOfSaved( entry ) && isPendingCopy( entry ) == false;
            if ( bSavedCopy && FileUtil::isFolder( entrySlotFolder ) )
                (void)FileUtil::removeFolder( entrySlotFolder );
        }
        VectorUtil::removeIf( listEntry, [&isCopyOfSaved, &isPendingCopy]( const Entry& entry )
        { return isCopyOfSaved( entry ) && isPendingCopy( entry ) == false; } );
    }

    const vector<EditorAutosaveCommands::Entry>& EditorAutosaveCommands::getRecoverable()
    {
        return EditorAutosaveCommandsInternal::getState()._listRecoverable;
    }

    AbsolutePath EditorAutosaveCommands::getSessionFolder()
    {
        const EditorAutosaveState* pState = EditorAutosaveCommandsInternal::findState();
        return pState != nullptr ? pState->_sessionFolder : AbsolutePath{};
    }

    const vector<EditorDocumentAutosaveEntry>& EditorAutosaveCommands::getRecoverableDocuments()
    {
        return EditorAutosaveCommandsInternal::getState()._listRecoverableDocument;
    }

    bool EditorAutosaveCommands::restoreDocument( uint32 index )
    {
        EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
        if ( index >= state._listRecoverableDocument.size() )
            return false;
        const EditorDocumentAutosaveEntry& entry = state._listRecoverableDocument[index];
        // 씬 복원과 같은 입구 규칙이다 — Play 중에는 거절한다(Stop 이 되돌릴 상태 위에 사본을 얹지 않는다, 감사 E-1)
        if ( EditorPlaySessionSubsystem::isStopped() == false )
        {
            SW_LOG_WARNING_ID( "EditorAutosaveCommands.DocumentRestoreDuringPlay", "Autosave: document '%#' was not restored - stop playing first", entry._documentPath );
            return false;
        }
        if ( entry._refusal.empty() == false )
        {
            SW_LOG_WARNING_ID( "EditorAutosaveCommands.DocumentRestoreRefused", "Autosave: document '%#' was not restored - %#", entry._documentPath, entry._refusal );
            return false;
        }
        string text;
        if ( entry.readText( text ) == false )
        {
            SW_LOG_WARNING_ID( "EditorAutosaveCommands.DocumentCopyUnreadable", "Autosave: the copy of document '%#' could not be read", entry._documentPath );
            return false;
        }
        // 문서 열기와 같은 길(에셋 포커스)이다 — 맞는 문서 패널이 받아 읽고, 읽은 직후 이 청을 꺼내 사본 글을 적용한다(takePendingDocumentRestore).
        // 상태 문서는 연 에셋이 없다 — 그 패널을 열면 패널이 자기 파일의 사본을 적용한다(`EditorStateDocumentPanel`).
        // 훑은 뒤 옮긴 문서는 지금 자리를 연다 — 상태 문서의 참조 글은 파일 id 그대로다.
        const expected<AssetReferenceTarget> document = AssetIndex::readReferenceText( entry._documentReference );
        if ( document.has_value() == false )
        {
            SW_LOG_WARNING_ID( "EditorAutosaveCommands.DocumentRestoreRefused", "Autosave: document '%#' was not restored - %#", entry._documentPath, "the original document is gone" );
            return false;
        }
        requestDocumentRestore( document->_path, std::move( text ) );
        EditorPanelRequestSubsystem& panelRequest = editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>();
        if ( entry._panelID.empty() )
        {
            editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( document->_path.c_str() );
            panelRequest.requestOpenPanelForDocument( document->_path ); // 받는 창이 닫혀 있으면 청을 꺼낼 패널이 없어 사본이 적용되지 않는다
        }
        else
        {
            panelRequest.requestOpenPanelByID( entry._panelID );
        }
        return true;
    }

    void EditorAutosaveCommands::requestDocumentRestore( string documentPath, string text )
    {
        EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
        state._pendingDocumentPath = std::move( documentPath );
        state._pendingDocumentText = std::move( text );
    }

    bool EditorAutosaveCommands::discardDocument( string_view copyPath )
    {
        vector<EditorDocumentAutosaveEntry>& listEntry = EditorAutosaveCommandsInternal::getState()._listRecoverableDocument;
        const ComparableDiskPath             copyKey   = PathUtil::makeComparableDiskPath( copyPath ); // 항목마다 견주는 고정 쪽은 한 번 접는다
        const auto                           found     = std::find_if( listEntry.begin(), listEntry.end(), [&copyKey]( const EditorDocumentAutosaveEntry& entry )
        { return PathUtil::isSameDiskPath( copyKey, entry._textAbs.str() ); } );
        if ( found == listEntry.end() )
            return false;
        const expected<FileWriteTarget> target = FileWriteTarget::open( found->_textAbs );
        if ( target.has_value() == false || isInsideSessionFolder( EditorAutosaveCommandsInternal::getFolder(), *target ) == false )
        {
            SW_LOG_ERROR_ID( "EditorAutosaveCommands.DiscardOutsideRoot", "Autosave: refused to discard '%#' - it is not under the autosave folder", found->_textAbs.str() );
            return false;
        }
        if ( FileUtil::removeFile( *target ).has_value() == false )
            return false; // 못 지운 사본은 후보에 남긴다(이유는 removeFile 이 경고로 남겼다). 지운 것처럼 빼면 다음 기동이 같은 사본을 또 묻는다
        SW_LOG_INFO_ID( "EditorAutosaveCommands.DocumentDiscarded", "Autosave: discarded the copy of document '%#'", found->_documentPath );
        listEntry.erase( found );
        return true;
    }

    bool EditorAutosaveCommands::peekPendingDocumentRestore( string_view& outDocumentPath, string_view& outText )
    {
        const EditorAutosaveState* pState = EditorAutosaveCommandsInternal::findState();
        if ( pState == nullptr )
            return false;
        outDocumentPath = pState->_pendingDocumentPath;
        outText         = pState->_pendingDocumentText;
        return pState->_pendingDocumentPath.empty() == false;
    }

    void EditorAutosaveCommands::cancelPendingDocumentRestore()
    {
        EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
        state._pendingDocumentPath.clear();
        state._pendingDocumentText.clear();
    }

    bool EditorAutosaveCommands::takePendingDocumentRestore( string_view documentPath, string& outText )
    {
        EditorAutosaveState* pState = EditorAutosaveCommandsInternal::findState();
        if ( pState == nullptr )
            return false;
        EditorAutosaveState& state = *pState;
        if ( state._pendingDocumentPath.empty() || state._pendingDocumentPath != documentPath )
            return false;
        outText                                        = std::move( state._pendingDocumentText );
        vector<EditorDocumentAutosaveEntry>& listEntry = state._listRecoverableDocument;
        for ( const EditorDocumentAutosaveEntry& entry : listEntry )
        {
            if ( entry.isCopyOf( documentPath ) )
                (void)FileUtil::tryRemoveFile( entry._textAbs ); // 문서가 dirty 로 메모리에 있다 — 남기면 다음 기동이 같은 사본을 또 묻는다
        }
        VectorUtil::removeIf( listEntry, [documentPath]( const EditorDocumentAutosaveEntry& entry )
        { return entry.isCopyOf( documentPath ); } );
        state._pendingDocumentPath.clear();
        state._pendingDocumentText.clear();
        ++state._restoredDocumentCount;
        SW_LOG_INFO_ID( "EditorAutosaveCommands.DocumentRestored", "Autosave: restored document '%#' from its copy - save to keep it", documentPath );
        return true;
    }

    bool EditorAutosaveCommands::requestRestore( uint32 index )
    {
        EditorAutosaveState& state = EditorAutosaveCommandsInternal::getState();
        if ( index >= state._listRecoverable.size() )
            return false;
        state._requestedSnapshotID = AssetPaths::normalizeAssetID( state._listRecoverable[index]._snapshotID );
        return true;
    }

    bool EditorAutosaveCommands::tryGetRecoverableIndex( const vector<Entry>& listEntry, string_view snapshotID, uint32& outIndex )
    {
        for ( uint32 index = 0; index < static_cast<uint32>( listEntry.size() ); ++index )
        {
            if ( AssetPaths::normalizeAssetID( listEntry[index]._snapshotID ) == snapshotID )
            {
                outIndex = index;
                return true;
            }
        }
        return false;
    }

    bool EditorAutosaveCommands::discard( string_view snapshotID )
    {
        vector<Entry>& listEntry = EditorAutosaveCommandsInternal::getState()._listRecoverable;
        uint32         index{ 0 };
        if ( tryGetRecoverableIndex( listEntry, AssetPaths::normalizeAssetID( snapshotID ), index ) == false )
            return false;
        const AbsolutePath              slotFolder = listEntry[index]._snapshotAbs.getParent();
        const expected<FileWriteTarget> target     = FileWriteTarget::open( slotFolder );
        if ( target.has_value() == false || isInsideSessionFolder( EditorAutosaveCommandsInternal::getFolder(), *target ) == false )
        {
            SW_LOG_ERROR_ID( "EditorAutosaveCommands.DiscardOutsideRoot", "Autosave: refused to discard '%#' - it is not under the autosave folder", slotFolder.str() );
            return false;
        }
        if ( FileUtil::isFolder( slotFolder ) && FileUtil::removeFolder( *target ).has_value() == false )
            return false; // 못 지운 칸은 후보에 남긴다(이유는 removeFolder 가 경고로 남겼다)
        SW_LOG_INFO_ID( "EditorAutosaveCommands.Discarded", "Autosave: discarded the copies of '%#'", listEntry[index]._sourceID );
        VectorUtil::removeAt( listEntry, index );
        return true;
    }

    bool EditorAutosaveCommands::isInsideSessionFolder( const AbsolutePath& autosaveRoot, const FileWriteTarget& target )
    {
        // 세션 폴더 아래 한 층 더(사본 자리)여야 한다. 뿌리 자신이나 세션 폴더 통째는 사본 하나가 아니다. 가두기는 연 폴더의 실제 자리로도 본다.
        return target.isUnder( autosaveRoot, RootInclusion::ExcludeRoot ) && FileUtil::isPathUnderFolder( autosaveRoot, target.getPath().getParent() );
    }

    AbsolutePath EditorAutosaveSession::makeFolder( const AbsolutePath& root ) const
    {
        return root.join( _sessionID );
    }

    bool EditorAutosaveSession::readOwner( const AbsolutePath& sessionFolder, string& outSessionID )
    {
        string ownerText;
        if ( FileUtil::readOptionalTextFile( sessionFolder.join( kOwnerFileName ), ownerText ) != ReadResult::Read )
            return false; // 주인 기록이 없으면 세션 폴더가 아니다(못 읽은 것은 읽기가 알렸다)
        outSessionID = EditorAutosaveCommandsInternal::findMetaValue( ownerText, "session" );
        return outSessionID.empty() == false;
    }

    bool EditorAutosaveSession::open( const AbsolutePath& root, const AbsolutePath& sessionsRoot, vector<AbsolutePath>& outListRecoveredFolder ) const
    {
        using Internal = EditorAutosaveCommandsInternal;
        outListRecoveredFolder.clear();
        StringBuilder<constant::buffer::kMax64> ownerBuilder;
        ownerBuilder.appendFormat( "session=%#\n", _sessionID );
        const AbsolutePath ownFolder = makeFolder( root );
        const AbsolutePath ownRecord = sessionsRoot.join( _sessionID ).join( kRecordFileName );
        // 앞선 인스턴스(모듈 리로드)가 남긴 주인 기록을 먼저 지운다 — 이번 열기가 지면 `removeOwned` 가 이번에 넘겨받은 폴더까지 지우지 않게
        const AbsolutePath ownOwnerFile = ownFolder.join( kOwnerFileName );
        if ( FileUtil::removeFile( ownOwnerFile ).has_value() == false )
            return false;
        vector<AbsolutePath> listOwnedFolder{ ownFolder };
        // 앞서 이 세션이 넘겨받은 폴더(모듈 리로드 · 백엔드 교체 뒤) — 주인 기록이 이 세션이다. 다시 복구 후보로 보인다.
        vector<AbsolutePath> listSessionFolder;
        (void)FileUtil::collectFolders( root, listSessionFolder, ScanDepth::TopOnly ); // 루트가 없으면 넘겨받은 폴더도 없다
        for ( const AbsolutePath& sessionFolder : listSessionFolder )
        {
            string     ownerID;
            const bool bOwnedOtherFolder = sessionFolder.isSamePath( ownFolder ) == false && readOwner( sessionFolder, ownerID ) && ownerID == _sessionID;
            if ( bOwnedOtherFolder )
            {
                outListRecoveredFolder.push_back( sessionFolder );
                listOwnedFolder.push_back( sessionFolder );
            }
        }
        if ( Internal::writeSessionRecord( ownRecord, listOwnedFolder ) == false )
            return false;
        // 주인이 끝난 파일 세션의 기록에 적힌 이 뿌리 아래 폴더를 넘겨받는다. 그 세션의 잠금을 쥔 채라, 동시에 기동한 다른 에디터는 잡지 못해 함께 넘겨받지 않는다.
        bool bEndedRecordsUpdated = true; // 끝난 세션의 기록을 지우거나 고쳐 쓰지 못하면 그 기록이 다음 회수에 다시 읽힌다
        FileSession::recoverAbandoned( sessionsRoot, [&]( const AbsolutePath& endedSessionFolder )
        {
            const AbsolutePath endedRecord = endedSessionFolder.join( kRecordFileName );
            string             recordText;
            if ( FileUtil::readOptionalTextFile( endedRecord, recordText ) != ReadResult::Read )
                return;
            vector<AbsolutePath> listLeftFolder; // 다른 에디터 상태 폴더(자동화 실행)의 것 · 넘겨받지 못한 것 — 그 뿌리를 여는 에디터가 거둔다
            for ( const string_view line : StringUtil::split( recordText, "\n", StringUtil::kSplitDropEmpty ) )
            {
                const optional<AbsolutePath> folder = AbsolutePath::tryMake( line );
                if ( folder.has_value() == false || FileUtil::isFolder( *folder ) == false )
                    continue; // 이미 지웠다
                if ( FileUtil::isPathUnderFolder( root, *folder ) == false )
                {
                    listLeftFolder.push_back( *folder );
                    continue;
                }
                // 지금 주인이 잠금을 쥔 이 끝난 세션일 때만 넘겨받는다. 기록을 고치지 못해 남은 옛 줄은 이미 다른 세션(살아 있을 수 있다)이 넘겨받은 폴더를 가리킨다.
                // 그 세션의 기록이 먼저 적혔으니 이 기록에서는 뺀다.
                // 주인 기록이 없는 폴더도 이 끝난 세션의 것이다(열다 끊긴 자기 폴더 · 지우다 끊긴 폴더). 넘겨받는 쪽은 주인을 끊김 없이 바꿔 쓰므로, 남의 폴더에 주인 기록이 없는 것은 그 주인이 지우는 중일 때뿐이다.
                string ownerID;
                if ( readOwner( *folder, ownerID ) && sessionsRoot.join( ownerID ).isSamePath( endedSessionFolder ) == false )
                    continue;
                // 이 세션의 기록에 먼저 적고 주인을 고친다 — 그 사이에 이 프로세스가 끝나도 다음 회수가 이 세션의 기록으로 넘겨받는다
                VectorUtil::addUnique( listOwnedFolder, *folder );
                if ( Internal::writeSessionRecord( ownRecord, listOwnedFolder ) == false || FileUtil::writeFile( folder->join( kOwnerFileName ), ownerBuilder.view() ).has_value() == false )
                {
                    listLeftFolder.push_back( *folder );
                    continue;
                }
                VectorUtil::addUnique( outListRecoveredFolder, *folder );
            }
            const bool bUpdated  = listLeftFolder.empty() ? FileUtil::removeFile( endedRecord ).has_value() : Internal::writeSessionRecord( endedRecord, listLeftFolder );
            bEndedRecordsUpdated = bEndedRecordsUpdated && bUpdated;
        } );
        // 자기 폴더의 주인 기록은 모두 됐을 때만 마지막에 쓴다 — `removeOwned` 가 이 기록으로 열기가 끝났는지 본다
        return bEndedRecordsUpdated && FileUtil::writeFile( ownOwnerFile, ownerBuilder.view() ).has_value();
    }

    void EditorAutosaveSession::removeOwned( const AbsolutePath& root, const AbsolutePath& sessionsRoot ) const
    {
        // 열기가 끝나지 않은 세션은 넘겨받은 폴더를 복구 후보로 보이지 못했다 — 지우지 않고 세션 기록과 함께 두어 다음 기동이 다시 넘겨받는다
        string ownOwnerID;
        if ( readOwner( makeFolder( root ), ownOwnerID ) == false || ownOwnerID != _sessionID )
        {
            SW_LOG_WARNING_ID( "EditorAutosaveSession.KeptUnopened", "Autosave: session '%#' did not finish opening - its folders under '%#' are kept for the next start", _sessionID, root.str() );
            return;
        }
        vector<AbsolutePath> listSessionFolder;
        (void)FileUtil::collectFolders( root, listSessionFolder, ScanDepth::TopOnly ); // 루트가 없으면 지울 것도 없다
        vector<AbsolutePath> listOwnedFolder;
        for ( const AbsolutePath& sessionFolder : listSessionFolder )
        {
            string ownerID;
            // 넘겨받은 폴더는 주인 기록을 이 세션 id 로 고쳐 썼다
            if ( readOwner( sessionFolder, ownerID ) && ownerID == _sessionID )
                listOwnedFolder.push_back( sessionFolder );
        }
        // 종료 때 세션 폴더(스냅샷 여러 개)를 한꺼번에 병렬로 지운다
        vector<uint8> listRemoved;
        const bool    bAllRemoved = engine::PathRemovalUtil::removePaths( listOwnedFolder, engine::PathRemovalType::Folder, listRemoved ) == listOwnedFolder.size();
        // 못 지운 폴더가 있으면 기록을 둔다. 기록 없이 남은 폴더는 주인이 끝난 세션이라 아무도 거두지 않는다. 다음 기동이 이 기록으로 넘겨받는다.
        if ( bAllRemoved == false )
            return;
        // 못 지우면 removeFile 이 알린다. 남은 기록의 폴더는 이미 없어 다음 회수가 건너뛰고 기록을 지운다.
        (void)FileUtil::removeFile( sessionsRoot.join( _sessionID ).join( kRecordFileName ) );
    }

    string EditorAutosaveCommands::makeSlotName( string_view sourceID )
    {
        // 칸은 자리가 아니라 정체다 — 옮긴 뒤의 사본 · 저장이 같은 칸을 잇고, 옛 자리에 새로 생긴 에셋이 남의 사본을 이어받지 않는다.
        return ModelImportUtil::makeFileStem( AssetIndex::makeIndexedReferenceText( sourceID ) );
    }

    string EditorAutosaveMeta::makeText() const
    {
        StringBuilder<constant::buffer::kMax512> builder; // 경로 · 참조 글이 들어 잘리면 안 된다. 넘치면 힙으로 늘린다
        builder.appendFormat( "source=%#\npanel=%#\nproject=%#\nsourceHash=%#\nsaved=%#\n", _sourceReference, _panelID, _projectRoot, _sourceContentHash, _savedTicks );
        return builder.toString();
    }

    EditorAutosaveMeta EditorAutosaveMeta::read( string_view metaText )
    {
        EditorAutosaveMeta meta;
        meta._sourceReference = EditorAutosaveCommandsInternal::findMetaValue( metaText, "source" );
        meta._panelID         = EditorAutosaveCommandsInternal::findMetaValue( metaText, "panel" );
        meta._projectRoot     = EditorAutosaveCommandsInternal::findMetaValue( metaText, "project" );
        (void)StringUtil::parseUint64( EditorAutosaveCommandsInternal::findMetaValue( metaText, "sourceHash" ), meta._sourceContentHash ); // 없으면 0 — 새 문서 · 새 씬으로 본다
        (void)StringUtil::parseInt64( EditorAutosaveCommandsInternal::findMetaValue( metaText, "saved" ), meta._savedTicks );              // 없으면 0 — 창이 "-" 로 보인다
        return meta;
    }

    string EditorAutosaveMeta::findRefusal( const ComparableDiskPath& projectKey, string_view what, bool bSourceResolved, const expected<uint64>& currentHash ) const
    {
        // 다른 프로젝트 · 바뀐 원본에는 적용하지 않는다. 사본이 오래된 원본 위에 덮여 남의 일을 지우지 않게 한다.
        // 바뀜은 내용 해시로 본다. 쓰기 시각은 체크아웃 · 복사가 내용과 따로 바꾸고, 같은 틱의 다시 쓰기는 시각이 같다.
        // 읽지 못한 원본은 기준과 견줄 수 없다. 0(새 문서)으로 보면 기록이 0 인 사본이 그 원본을 덮는다.
        if ( PathUtil::isSameDiskPath( projectKey, _projectRoot ) == false )
            return "it was written for another project";
        const bool  bSourceGone = bSourceResolved == false || ( currentHash.has_value() && *currentHash == 0 && _sourceContentHash != 0 );
        const utf8* pReason     = nullptr;
        if ( bSourceGone )
            pReason = " is gone";
        else if ( currentHash.has_value() == false )
            pReason = " could not be read";
        else if ( *currentHash != _sourceContentHash )
            pReason = " changed after this copy";
        if ( pReason == nullptr )
            return string();
        string refusal( "the original " );
        refusal.append( what ).append( pReason );
        return refusal;
    }

    expected<uint64> EditorAutosaveCommands::computeSourceHash( string_view sourceID )
    {
        const optional<DiskPath> sourcePath = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( sourceID );
        if ( sourcePath.has_value() == false || FileUtil::isRegularFile( *sourcePath ) == false )
            return uint64{ 0 };
        return ContentHash::computeFile( *sourcePath );
    }

    expected<uint64> EditorAutosaveCommands::computeDocumentSourceHash( const EditorDocumentAutosaveEntry& entry )
    {
        if ( entry._panelID.empty() )
            return computeSourceHash( entry._documentPath );
        const optional<AbsolutePath> filePath = EditorDocumentAutosaveEntry::resolveFileID( entry._documentPath );
        if ( filePath.has_value() == false || FileUtil::isRegularFile( *filePath ) == false )
            return uint64{ 0 };
        return ContentHash::computeFile( *filePath );
    }

    SW_EDITOR_SUBSYSTEM( EditorAutosaveSubsystem );
} // namespace sw::editor

#include "EditorAutosaveCommands.cpp.gen.inl"
