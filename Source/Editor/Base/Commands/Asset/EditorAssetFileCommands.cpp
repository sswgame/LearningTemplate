#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetFileCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Asset/AssetImportRules.h"
#include "Dev/Tools/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Asset/EditorAssetWriteKey.h"
#include "Editor/Base/Asset/EditorFileTransaction.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorAssetFileCommandsInternal
        {
            [[nodiscard]] static bool tryGetExplorerLaunchCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EditorAssetSubsystem* const pAssets = editor::EditorSubsystem::findSubsystem<EditorAssetSubsystem>();
                if ( pAssets == nullptr )
                    return false;
                outValue = static_cast<float64>( pAssets->getExplorerLaunchCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetExplorerCommandWellFormed( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                EditorAssetSubsystem* const pAssets = editor::EditorSubsystem::findSubsystem<EditorAssetSubsystem>();
                if ( pAssets == nullptr )
                    return false;
                const string_view command{ pAssets->getLastExplorerCommand() };
#if defined( SW_PLATFORM_WINDOWS )
                constexpr string_view kPrefix = "explorer.exe /select,\"";
                // 경로 부분에 슬래시가 남으면 explorer 가 선택하지 않고 내 문서를 연다(`makeFileExplorerCommand` 의 함정).
                const bool bPrefixed   = command.size() > kPrefix.size() + 1 && command.substr( 0, kPrefix.size() ) == kPrefix && command.back() == '"';
                const bool bWellFormed = bPrefixed && command.find( '/', kPrefix.size() ) == string_view::npos;
#else
                constexpr string_view kPrefix     = "xdg-open \"";
                const bool            bWellFormed = command.size() > kPrefix.size() && command.substr( 0, kPrefix.size() ) == kPrefix && command.back() == '"';
#endif
                outValue = bWellFormed ? 1.0 : 0.0;
                return true;
            }

            static DevCommandResult runExplorerDryRun( const vector<string>& listArgument )
            {
                bool                        bDryRun       = false;
                const bool                  bReadArgument = StringUtil::tryParseBool( listArgument[0], bDryRun );
                EditorAssetSubsystem* const pAssets       = editor::EditorSubsystem::findSubsystem<EditorAssetSubsystem>();
                if ( bReadArgument == false || pAssets == nullptr )
                    return DevCommandFailure::invalidArguments();
                pAssets->setExplorerDryRun( bDryRun );
                return DevCommandReply::okFormat( "explorer dry run %#", listArgument[0] );
            }

            /**
             * @brief 지우기 실패를 토스트로 알립니다(로그만 남기면 사용자는 지운 줄 안다). 셸이 없으면(헤드리스 테스트) 로그만 남는다.
             * @details 휴지통이 못 받는 항목은 셸이 영구 삭제 경고(`FOF_WANTNUKEWARNING`)로 묻고, "아니요" 면 옮기지 않은 채 실패로 돌아온다.
             */
            static void notifyDeleteFailed( const AbsolutePath& path, const utf8* pReason )
            {
                EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotifications == nullptr )
                    return;
                fixed_string<constant::buffer::kMax1024> message;
                formatstring( message, "%# - %#", path.str(), pReason );
                pNotifications->push( { "Delete failed", string_view{ message }, NotificationType::Error } );
            }

            static DevCommandResult runNotifyReveal( const vector<string>& listArgument )
            {
                EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotifications == nullptr )
                    return DevCommandFailure::invalidArguments();
                EditorNotificationDesc desc{ "Reveal", listArgument[0], NotificationType::Success };
                desc._revealPath = listArgument[0];
                pNotifications->push( desc );
                return DevCommandReply::ok( "toast with Show in Explorer pushed" );
            }

            /** @brief `_2` 부터 세다 멈추는 상한입니다. */
            static constexpr uint32 kMaxUniqueSuffix = 10000;

            /** @brief 참조 파일 하나에 쓸 글입니다. 적용 전에 모두 만들고, 쓰기가 하나라도 지면 `_originalText` 로 되돌린다. */
            struct PreparedRewrite
            {
                string   _referrerID;  ///< 옮긴 뒤의 에셋 id(참조자도 함께 옮기면 새 id). 설정 파일이면 프로젝트 루트 기준 경로
                DiskPath _referrerAbs; ///< 옮긴 뒤의 디스크 경로
                string   _originalText;
                string   _rewrittenText;
                uint64   _originalHash{ 0 }; ///< 읽은 때의 파일 내용 해시. 옮기는 사이 밖에서 바뀐 참조 파일을 쓰기 문이 거절한다
                bool     _bConfig{ false };  ///< 설정 파일(`Config/…`) · CMake 파일이다 — 에셋 색인 · 열린 문서의 줄이 아니다

                /** @brief 참조 파일 @p path 의 글과 그 내용 해시를 읽습니다. 해시가 먼저라 둘 사이에 바뀐 파일도 거절된다. */
                [[nodiscard]] bool readOriginal( const DiskPath& path )
                {
                    const expected<uint64> hash = ContentHash::computeFile( path );
                    if ( hash.has_value() == false || FileUtil::readTextFile( path, _originalText ).has_value() == false )
                        return false;
                    _originalHash = *hash;
                    return true;
                }
            };

            /** @brief 에셋 id 의 도메인입니다(`game` · `common` · `engine` …). 옮기기 미리보기가 바깥 참조를 도메인별로 묶는다. */
            static string getDomainOf( string_view assetID )
            {
                const AssetPaths::DomainParts parts = AssetPaths::parseDomain( assetID );
                return string( parts._domain.empty() ? assetID : parts._domain );
            }

            /** @brief 계획이 지는 이유를 서식 글로 덮어 씁니다(`_failure` 에 이어 붙이지 않는다). */
            template <typename... Args>
            static void setFailure( EditorAssetMovePlan& outPlan, string_view format, Args&&... args )
            {
                outPlan._failure.clear();
                StringBuilder<>::appendFormatTo( outPlan._failure, format, args... );
            }

            /**
             * @brief 참조 파일마다 옮긴 뒤 쓸 글을 만듭니다. 경로 칸 밖에서 옮기는 에셋을 적은 곳(고칠 수 없는 참조)은 @p inoutPlan 의 목록에 남긴다.
             * @return 읽지 못한 참조 파일이 있으면 false 입니다(`_failure` 에 이유).
             */
            [[nodiscard]] static bool prepareRewrites( const AssetReferenceFields& params, const EditorAssetIndex& index, EditorAssetMovePlan& inoutPlan,
                                                       vector<PreparedRewrite>& outListRewrite )
            {
                vector<AssetReferenceFields::RewriteRule> listRule;
                for ( const EditorAssetMove& move : inoutPlan._listMove )
                {
                    const vector<AssetReferenceFields::RewriteRule> listMoveRule = params.makeRewriteRules( move._oldID, move._newID, false );
                    listRule.insert( listRule.end(), listMoveRule.begin(), listMoveRule.end() );
                }
                // 폴더를 옮기면 옮기는 수 · 참조 파일 수가 함께 는다 — 참조 파일마다 옮기기 목록을 훑지 않게 옛 id 로 찾는다.
                unordered_map<string, size_t> mapMoveIndex;
                mapMoveIndex.reserve( inoutPlan._listMove.size() );
                for ( size_t moveIndex = 0; moveIndex < inoutPlan._listMove.size(); ++moveIndex )
                {
                    mapMoveIndex.emplace( inoutPlan._listMove[moveIndex]._oldID, moveIndex );
                }
                // 참조자 파일 목록(지금 id) — 파일 하나가 여러 원본을 적어도 한 번 고친다
                vector<string>        listReferrerID;
                unordered_set<string> uniqueReferrerID;
                for ( const EditorAssetMove& move : inoutPlan._listMove )
                {
                    vector<EditorAssetReference> listReference;
                    index.findReferrers( move._oldID, listReference );
                    for ( const EditorAssetReference& reference : listReference )
                    {
                        if ( reference._bByGUID == false && uniqueReferrerID.insert( reference._referrerPath ).second ) // GUID 로 적은 참조는 옮겨도 그대로 맞다 — 고칠 글이 없다
                            listReferrerID.push_back( reference._referrerPath );
                    }
                }
                for ( const string& referrerID : listReferrerID )
                {
                    if ( AssetRedirect::isTable( referrerID ) )
                        continue; // 리다이렉트 표의 옛 경로 줄은 고칠 참조가 아니다
                    const AssetPaths&        assetPaths   = editor::EditorSubsystem::getSubsystem<AssetPaths>();
                    const optional<DiskPath> referrerFile = assetPaths.findLooseFile( referrerID ); // 해석 하나(붙인 도메인 · 대소문자 규칙)
                    // 임포트 산출물의 글(임포터가 쓴 머티리얼 · 프리팹)은 임포터가 원본에서 다시 쓴다 — 손으로 고치면 다음 임포트가 덮는다(언리얼 재임포트와 같다)
                    if ( referrerFile.has_value() && ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().isImportOutput( assetPaths.getRootFolderPath(), *referrerFile, referrerID ) )
                        continue;
                    PreparedRewrite rewrite{};
                    if ( referrerFile.has_value() == false || rewrite.readOriginal( *referrerFile ) == false )
                    {
                        setFailure( inoutPlan, "could not read the referencing file '%#'", referrerID );
                        return false;
                    }
                    rewrite._rewrittenText = rewrite._originalText;
                    const auto itMove      = mapMoveIndex.find( referrerID );
                    if ( itMove != mapMoveIndex.end() )
                    {
                        rewrite._referrerID  = inoutPlan._listMove[itMove->second]._newID;
                        rewrite._referrerAbs = inoutPlan._listMove[itMove->second]._destinationAbs;
                    }
                    else
                    {
                        rewrite._referrerID  = referrerID;
                        rewrite._referrerAbs = *referrerFile;
                        VectorUtil::addUnique( inoutPlan._listOutsideDomain, getDomainOf( referrerID ) );
                    }
                    if ( params.rewrite( rewrite._rewrittenText, AssetReferenceFields::getSyntaxOf( referrerID ), listRule ) == 0 )
                    {
                        // 역색인은 글에서 경로 모양을 찾고, 고치기는 경로 칸만 본다 — 칸 밖(주석)이거나 목록에 없는 칸이다. 고치지 못한 참조를 남기고 옮기지 않는다.
                        inoutPlan._listUnfixedReferrer.push_back( referrerID );
                        continue;
                    }
                    inoutPlan._listReferrerID.push_back( referrerID );
                    outListRewrite.push_back( std::move( rewrite ) );
                }
                return prepareConfigRewrites( params, listRule, inoutPlan, outListRewrite );
            }

            /**
             * @brief 설정 파일(`AssetReferenceFields::collectConfigFiles`)의 경로 칸 · 에셋 id glob 패턴 칸과 CMake 파일의 경로 인자를 같은 규칙으로 고칠 글을 @p outListRewrite 끝에 더합니다.
             * @details 에셋 색인(역참조)은 Content 만 보므로 여기서 훑는다 — 산출물 자리를 옮긴 뒤 팩 패턴이 옛 자리를 가리킨 일이 있었다.
             *          `py -3 -m Scripts move-asset` 의 `rewrite_config_patterns` 와 같은 규칙이다.
             * @return 설정 폴더 · 파일을 읽지 못하면 false 입니다(`_failure` 에 이유).
             */
            [[nodiscard]] static bool prepareConfigRewrites( const AssetReferenceFields& params, const vector<AssetReferenceFields::RewriteRule>& listRule, EditorAssetMovePlan& inoutPlan,
                                                             vector<PreparedRewrite>& outListRewrite )
            {
                const AbsolutePath&            projectRoot    = ProcessRoots::get()._project;
                const optional<vector<string>> listConfigFile = params.collectConfigFiles( projectRoot );
                if ( listConfigFile.has_value() == false )
                {
                    inoutPlan._failure = "could not list the config files";
                    return false;
                }
                // 프로젝트 루트 기준 파일 하나를 읽어 @p rewriteText 로 고치고, 고친 곳이 있으면 목록에 더한다.
                const auto addRewrite = [&]( const string& projectFile, const auto& rewriteText )
                {
                    PreparedRewrite rewrite{};
                    rewrite._referrerID  = projectFile;
                    rewrite._referrerAbs = projectRoot.join( projectFile );
                    rewrite._bConfig     = true;
                    if ( rewrite.readOriginal( rewrite._referrerAbs ) == false )
                    {
                        setFailure( inoutPlan, "could not read the config file '%#'", projectFile );
                        return false;
                    }
                    rewrite._rewrittenText = rewrite._originalText;
                    if ( rewriteText( rewrite._rewrittenText ) == 0 )
                        return true;
                    inoutPlan._listReferrerID.push_back( projectFile );
                    // 설정 · CMake 파일은 어느 콘텐츠 도메인에도 들지 않는다 — 미리보기의 바깥 참조 목록에 파일 경로 그대로 보여 무엇을 고치는지 알린다.
                    VectorUtil::addUnique( inoutPlan._listOutsideDomain, projectFile );
                    outListRewrite.push_back( std::move( rewrite ) );
                    return true;
                };
                for ( const string& configFile : *listConfigFile )
                {
                    const bool bRead = addRewrite( configFile, [&]( string& inoutText )
                    {
                        const uint32 count = params.isConfigReferrer( configFile ) ? params.rewrite( inoutText, AssetReferenceSyntax::JSON, listRule ) : 0u;
                        return count + params.rewriteConfigPatterns( configFile, inoutText, listRule );
                    } );
                    if ( bRead == false )
                        return false;
                }
                // CMake 파일(`_listCMakeFile`)도 에셋 색인 밖이라 여기서 고친다 — 커밋 전 검사 · move-asset 이 보는 참조 파일과 같은 목록이다.
                for ( const string& cmakeFile : params.getCMakeFiles() )
                {
                    if ( addRewrite( cmakeFile, [&]( string& inoutText )
                    { return params.rewrite( inoutText, AssetReferenceSyntax::CMake, listRule ); } ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 글 @p text 가 옮기는 에셋을 경로나 GUID 로 적었으면 true 입니다. */
            static bool hasMovedReference( const string& text, const EditorAssetMovePlan& plan )
            {
                if ( text.empty() )
                    return false;
                string scratch = text;
                for ( const EditorAssetMove& move : plan._listMove )
                {
                    const string&             oldID             = move._oldID;
                    const optional<AssetGUID> guid              = AssetIndex::resolveGUID( oldID );
                    const bool                bHasGUIDReference = guid.has_value() && text.find( AssetIndex::makeReferenceText( *guid ) ) != string::npos;
                    if ( EditorAssetFileCommandsInternal::replaceReference( scratch, oldID, oldID ) > 0 || bHasGUIDReference )
                        return true;
                }
                return false;
            }

            /** @brief 옮긴 에셋의 옛 id 들 뒤에 새 id 들을 이은 목록입니다(색인이 다시 읽을 줄). */
            static vector<string> collectMovedIDs( const EditorAssetMovePlan& plan )
            {
                vector<string> listID;
                listID.reserve( plan._listMove.size() * 2 );
                for ( const EditorAssetMove& move : plan._listMove )
                {
                    listID.push_back( move._oldID );
                }
                for ( const EditorAssetMove& move : plan._listMove )
                {
                    listID.push_back( move._newID );
                }
                return listID;
            }

            /**
             * @brief 옮기는 모델 원본마다 그 모델이 꺼낸 이미지의 옮기기(`ModelImporter::collectImageMoves`)를 @p inoutListMove 끝에 더합니다. 이미 목록에 있는 파일은 더하지 않는다.
             * @return 이미지 폴더를 훑지 못하면 false 입니다.
             */
            [[nodiscard]] static bool appendModelImageMoves( vector<EditorAssetMove>& inoutListMove )
            {
                vector<pair<AbsolutePath, AbsolutePath>> listImage;
                unordered_set<string>                    uniqueSource;
                for ( const EditorAssetMove& move : inoutListMove )
                {
                    uniqueSource.insert( move._sourceAbs.str() );
                    if ( ModelImporter::collectImageMoves( move._sourceAbs, move._destinationAbs, listImage ) == false )
                        return false;
                }
                for ( const pair<AbsolutePath, AbsolutePath>& image : listImage )
                {
                    if ( uniqueSource.insert( image.first.str() ).second == false )
                        continue;
                    EditorAssetMove move{ image.first, image.second };
                    move._bRenewGUID = AssetMeta::isSidecarPath( image.first.str() ) ? SW_TRUE : SW_FALSE;
                    inoutListMove.push_back( std::move( move ) );
                }
                return true;
            }

            /**
             * @brief 옮기기 목록에 원본 곁 `.meta` 의 옮기기를 더한 목록입니다 — 정체성은 원본과 함께 간다(유니티가 .meta 를 함께 옮기는 것과 같다).
             * @details 폴더 옮기기(`collectFolderMoves`)는 안의 `.meta` 를 이미 들고 있으므로 겹치지 않게 더하지 않는다.
             */
            static vector<EditorAssetMove> appendSidecarMoves( const vector<EditorAssetMove>& listMove )
            {
                vector<EditorAssetMove> listResult = listMove;
                // 옮기기마다 목록을 훑지 않는다(폴더를 옮기면 옮기는 파일 수의 제곱) — 곁 파일 경로는 원본 경로에 접미를 붙인 것이라 구분자만 맞추면 같은 글이다.
                unordered_set<string> uniqueSource;
                for ( const EditorAssetMove& move : listMove )
                {
                    uniqueSource.insert( move._sourceAbs.str() );
                }
                for ( const EditorAssetMove& move : listMove )
                {
                    const AbsolutePath sidecar = AssetMeta::makePath( move._sourceAbs );
                    if ( AssetMeta::isSidecarPath( move._sourceAbs.str() ) || FileUtil::isRegularFile( sidecar ) == false )
                        continue;
                    if ( uniqueSource.count( sidecar.str() ) == 0 )
                        listResult.push_back( EditorAssetMove{ sidecar, AssetMeta::makePath( move._destinationAbs ) } );
                }
                return listResult;
            }

            /**
             * @brief 옮기는 `.meta` 마다 원본 이름(`AssetImportRules::renameSource`)을 새 이름으로 쓴 글을 @p inoutListRewrite 끝에 더합니다(내용 주소 · 임포트 예외 · 산출물 표는 그대로). GUID 는 모델을 따라가는 꺼낸 이미지(`_bRenewGUID`)만 새 id 에서 다시 짓는다. 글이 같으면 더하지 않는다.
             * @return `.meta` 를 읽지 못하면 false 입니다(`_failure` 에 이유 — 아무것도 옮기지 않는다).
             */
            [[nodiscard]] static bool prepareSidecarRewrites( EditorAssetMovePlan& inoutPlan, vector<PreparedRewrite>& inoutListRewrite )
            {
                for ( size_t moveIndex = 0; moveIndex < inoutPlan._listMove.size(); ++moveIndex )
                {
                    const EditorAssetMove& move = inoutPlan._listMove[moveIndex];
                    if ( AssetMeta::isSidecarPath( move._sourceAbs.str() ) == false )
                        continue;
                    PreparedRewrite     rewrite{};
                    AssetMeta           meta;
                    optional<AssetGUID> guid;
                    if ( rewrite.readOriginal( move._sourceAbs ) )
                        guid = meta.parseXML( rewrite._originalText, move._oldID );
                    if ( guid.has_value() == false )
                    {
                        setFailure( inoutPlan, "could not read the asset identity '%#' - nothing was moved", move._oldID );
                        return false;
                    }
                    const string_view newSourceAbs = AssetMeta::getSourcePath( move._destinationAbs.str() );
                    AssetImportRules::renameSource( meta, newSourceAbs );
                    if ( move._bRenewGUID == SW_TRUE )
                        meta._guid = AssetGUID::fromName( AssetMeta::getSourcePath( move._newID ) ).toString();
                    rewrite._rewrittenText = meta.toXML();
                    if ( rewrite._rewrittenText == rewrite._originalText )
                        continue;
                    rewrite._referrerID  = move._newID;
                    rewrite._referrerAbs = move._destinationAbs;
                    inoutListRewrite.push_back( std::move( rewrite ) );
                }
                return true;
            }

            /** @brief 정체성 규칙(`Config/Dev/AssetIdentity.json`)을 읽습니다. 읽지 못하면 오류를 남기고 false 입니다(규칙 없이 정체성을 쓰지 않는다). */
            [[nodiscard]] static bool loadIdentityRules( AssetIdentityRules& outRules ) { return AssetIdentityProjectRules::load( ProcessRoots::get()._project, outRules ); }

            /** @brief 막 생긴 파일(새로 만들기 · 복제 · 가져오기)에 새 GUID 를 줍니다. 콘텐츠 트리 밖이면 정체성이 없다(할 일 없음). */
            [[nodiscard]] static bool assignNewIdentity( const AbsolutePath& absPath )
            {
                const string       assetID = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( absPath );
                AssetIdentityRules rules;
                if ( assetID.empty() )
                    return true;
                return loadIdentityRules( rules ) && AssetImportRules{ rules }.assignNewIdentity( absPath, assetID );
            }

            /**
             * @brief 막 잡은 자리 @p reservedAbs(`makeUniquePath` · `reserveUniquePath` — 빈 파일로 잡는다)에 쓴 새 에셋에 정체성을 줍니다.
             * @details 쓰기(@p bWritten)나 정체성 주기가 지면 잡은 자리와 새로 생긴 `.meta` 를 지우고 오류를 남긴다. 남기면 틀 · 원본의 GUID 를 든 사본(참조가 엉뚱한 쪽으로 풀린다)이나
             *          0 바이트 에셋이 콘텐츠 트리에 남는다. 잡기 전부터 있던 `.meta` 는 남의 것이라 건드리지 않는다.
             */
            [[nodiscard]] static bool finishNewAsset( const AbsolutePath& reservedAbs, bool bWritten )
            {
                if ( reservedAbs.empty() )
                    return false; // 이름을 잡지 못했다(잡기가 알렸다)
                const AbsolutePath metaPath     = AssetMeta::makePath( reservedAbs );
                const bool         bMetaExisted = FileUtil::isRegularFile( metaPath );
                if ( bWritten && assignNewIdentity( reservedAbs ) )
                    return true;
                (void)FileUtil::removeFile( reservedAbs ); // 지우지 못하면 removeFile 이 알린다
                if ( bMetaExisted == false )
                    (void)FileUtil::removeFile( metaPath );
                SW_LOG_ERROR_ID( "EditorAssetFileCommands.NewAssetDiscarded", "'%#' was not created - writing it or giving it a new asset identity failed (see above)", reservedAbs.str() );
                return false;
            }

            /** @brief @p absolutePath 가 읽기 전용(`AssetWriter::findReadOnlyAtOrUnder`)이면 계획의 실패 이유를 적고 true 입니다 — 옮기기 계획은 알림 대신 `_failure` 로 이유를 돌려준다. */
            [[nodiscard]] static bool rejectReadOnly( const DiskPath& absolutePath, EditorAssetMovePlan& inoutPlan )
            {
                const optional<string> readOnlyPath = AssetWriter::findReadOnlyAtOrUnder( absolutePath );
                if ( readOnlyPath.has_value() == false )
                    return false;
                setFailure( inoutPlan, "'%#' is read-only (not checked out) - lock it first, nothing was moved", *readOnlyPath );
                return true;
            }

            /**
             * @brief 원본 임포트 잡이 돌거나 기다리면 true 입니다. 그동안 옮기기 · 지우기는 거절한다.
             * @details 워커가 옛 자리에 산출물(`.mesh` · 옆 폴더 · `import.stamp`)을 다시 써서, 지운 원본의 산출물이 되살아나거나 옮긴 원본의 산출물이 옛 폴더에 남는다.
             *          어느 산출물이 어느 원본 것인지는 임포터마다 달라 잡 하나라도 돌면 막는다(유니티도 임포트 중에는 에셋 작업을 받지 않는다). 셸 없는 테스트 호스트에는 임포트가 없다.
             */
            [[nodiscard]] static bool isImportBusy()
            {
                const AssetHotReloadSubsystem* const pHotReload = editor::EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
                return pHotReload != nullptr && pHotReload->isImportBusy();
            }

            /** @brief 지우기 전 확인이다 — 임포트 중(`isImportBusy`), 열린 문서(`rejectOpenDocumentDelete`), 읽기 전용(`AssetWriter::warnIfReadOnly`, 저장 · 옮기기와 같은 확인). 거절하면 이유를 알리고 true 입니다. */
            [[nodiscard]] static bool rejectDelete( const AbsolutePath& absolutePath )
            {
                if ( isImportBusy() )
                {
                    SW_LOG_WARNING_ID( "EditorAssetFileCommands.DeleteRefusedImportBusy", "Not deleted - an asset import is running, try again when it finishes: '%#'", absolutePath.str() );
                    return true;
                }
                return rejectOpenDocumentDelete( absolutePath ) || AssetWriter::warnIfReadOnly( absolutePath, SW_LOCKEYREF( "EdCommon", "DeleteRefusedTitle" ) );
            }

            /**
             * @brief @p absolutePath(파일, 또는 폴더면 그 아래)에 열린 문서가 있으면 지우기를 거절하고 이유를 알린 뒤 true 입니다(감사 P0-4).
             * @details 연 문서를 지우면 다음 저장(Ctrl+S)이 파일을 되살린다. 유니티 · Godot 는 GUID · UID 로 연 문서를 끊고, 이 엔진은 경로가 정체라 거절이 그 자리다.
             */
            [[nodiscard]] static bool rejectOpenDocumentDelete( const AbsolutePath& absolutePath )
            {
                const string deletedID = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( absolutePath );
                if ( deletedID.empty() )
                    return false; // 콘텐츠 트리 밖 파일은 문서로 열 수 없다
                vector<EditorOpenDocument> listOpen;
                EditorAssetFileCommandsInternal::collectOpenDocuments( listOpen );
                const optional<string> openDocument = EditorAssetFileCommands::findOpenDocumentAtOrUnder( deletedID, listOpen );
                if ( openDocument.has_value() == false )
                    return false;
                SW_LOG_WARNING_ID( "EditorAssetFileCommands.DeleteRefusedOpenDocument", "Not deleted - '%#' is open in an editor, close it first", *openDocument );
                EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
                if ( pNotifications != nullptr )
                {
                    pNotifications->push( { SW_LOCKEY( "EdCommon", "DeleteRefusedTitle" ),
                                            SW_LOCKEYFORMAT( "EdCommon", "OpenDocumentNotDeleted", TextArgumentList().addText( "path", *openDocument ) ),
                                            NotificationType::Warning } );
                }
                return true;
            }

            /** @brief 에셋 이름 규칙에 맞는 이름이면 true 입니다(비어 있지 않고 `[a-z0-9_.-]` 만, `.` 로 시작하지 않는다). */
            static bool isValidAssetName( string_view name )
            {
                if ( name.empty() || name.front() == '.' )
                    return false;
                for ( const utf8 ch : name )
                {
                    // 이름 한 마디라 폴더 구분자는 받지 않고, 새 이름은 소문자다(`AssetPaths::validateLowercaseAssetName`).
                    const bool bLowerIDChar = CharUtil::isUpper( ch ) == false && AssetReferenceFields::isAssetIDChar( ch );
                    if ( ch == '/' || bLowerIDChar == false )
                        return false;
                }
                return true;
            }

            /** @brief @p folderAbs 안에 `<stem><suffix>`(있으면 `<stem>_2<suffix>` 부터)를 만들어 자리를 잡고 그 경로를 돌려줍니다(`FileUtil::reserveUniquePath`, 접미사가 비면 폴더). 못 잡으면 빈 글입니다. */
            static AbsolutePath makeUniquePath( const AbsolutePath& folderAbs, string_view stem, string_view suffix )
            {
                // 만들기가 곧 자리 잡기다(`reserveUniquePath`) — "있나 보고 고르기" 는 번호를 다 쓰면 있는 파일을 돌려줘 덮어썼다. 접미사가 빈 글이면 폴더다.
                return FileUtil::reserveUniquePath( folderAbs.join( stem ), suffix, suffix.empty() ? FileEntryType::Folder : FileEntryType::File, EditorAssetFileCommandsInternal::kMaxUniqueSuffix, "_" );
            }

            /**
             * @brief 글 안의 @p oldID 를 @p newID 로 바꿉니다. 경로 글자(`[a-z0-9_./-]`)가 바로 앞뒤에 붙은 곳은 바꾸지 않습니다(`a.material` 이 `aa.material` 안에서 바뀌지 않게).
             * @return 바꾼 수입니다. 대소문자는 가리지 않고 찾는다.
             */
            static uint32 replaceReference( string& inoutText, string_view oldID, string_view newID )
            {
                if ( oldID.empty() )
                    return 0;
                uint32 replaceCount{ 0 };
                size_t offset{ 0 };
                while ( offset + oldID.size() <= inoutText.size() )
                {
                    const string_view window{ inoutText.data() + offset, oldID.size() };
                    const bool        bMatched          = StringUtil::startsWith( window, oldID, TextCase::IgnoreCase );
                    const bool        bBefore           = offset == 0 || AssetReferenceFields::isAssetIDChar( inoutText[offset - 1] ) == false;
                    const size_t      endIndex          = offset + oldID.size();
                    const bool        bAfter            = endIndex == inoutText.size() || AssetReferenceFields::isAssetIDChar( inoutText[endIndex] ) == false;
                    const bool        bReplaceReference = bMatched && bBefore && bAfter;
                    if ( bReplaceReference )
                    {
                        inoutText.replace( offset, oldID.size(), newID.data(), newID.size() );
                        offset += newID.size();
                        ++replaceCount;
                        continue;
                    }
                    ++offset;
                }
                return replaceCount;
            }

            /**
             * @brief 지금 열린 문서를 모읍니다 — 에셋 파일을 연 문서 패널(`IEditorPanelSubsystem::collectOpenDocuments`)과 소스 파일이 있는 활성 씬(미저장은 `EditorSceneSessionSubsystem::isSceneUnsaved`).
             * @details 패널 서비스가 없는 호스트(셸 없는 테스트)는 연 패널이 없다 — 씬만 본다.
             */
            static void collectOpenDocuments( vector<EditorOpenDocument>& outList )
            {
                const IEditorPanelSubsystem* const pPanelSubsystem = editor::EditorSubsystem::findSubsystem<IEditorPanelSubsystem>(); // 셸 없는 테스트 호스트에는 패널이 없다
                if ( pPanelSubsystem != nullptr )
                    pPanelSubsystem->collectOpenDocuments( outList );
                const Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
                if ( pScene == nullptr || pScene->getSourcePath().empty() )
                    return;
                const EditorSceneSessionSubsystem* const pSceneSession = editor::EditorSubsystem::findSubsystem<EditorSceneSessionSubsystem>();
                outList.push_back( EditorOpenDocument{ pScene->getSourcePath(), {}, pSceneSession != nullptr && pSceneSession->isSceneUnsaved() } ); // 씬의 새 참조는 옮긴 뒤 메모리에서 바꿔 끼운다(`remapSceneAssetPaths`)
            }

            /** @brief `showInFileExplorer` 가 실행할 명령줄입니다(경로가 비면 빈 문자열). 실행 없이 인자를 단언할 수 있게 따로 둔다. */
            static string makeFileExplorerCommand( string_view absolutePath )
            {
                if ( absolutePath.empty() )
                    return {};

                const string path = PathUtil::normalizeSeparators( absolutePath );
                string       command;
#if defined( SW_PLATFORM_WINDOWS )
                // explorer 는 백슬래시만 받는다. 슬래시를 주면 선택이 안 되고 내 문서를 연다.
                string windowsPath = path;
                for ( utf8& ch : windowsPath )
                {
                    if ( ch == '/' )
                        ch = '\\';
                }
                StringBuilder<constant::buffer::kMax512> commandBuilder;
                commandBuilder.appendFormat( "explorer.exe /select,\"%#\"", windowsPath );
                command = commandBuilder.toString();
#else
                // 리눅스 파일 관리자에는 "선택한 채로 열기" 표준이 없다. 그래서 폴더까지만 연다.
                StringBuilder<constant::buffer::kMax512> commandBuilder;
                commandBuilder.appendFormat( "xdg-open \"%#\"", PathUtil::getFolderPart( path ) );
                command = commandBuilder.toString();
#endif
                return command;
            }
        };
    } // namespace

    void EditorAssetFileCommands::splitAssetName( string_view fileName, string& outStem, string& outSuffix )
    {
        const size_t dot = fileName.find( '.' );
        if ( dot == string_view::npos || dot == 0 )
        {
            outStem = string{ fileName };
            outSuffix.clear();
            return;
        }
        outStem   = string{ fileName.substr( 0, dot ) };
        outSuffix = string{ fileName.substr( dot ) };
    }

    optional<AbsolutePath> EditorAssetFileCommands::findOperationPath( string_view assetID )
    {
        // 옮기기 · 지우기의 대상은 기본 파일이다. 찾은 경로는 플랫폼 전용 파일일 수 있어 있는지만 묻는다.
        const bool bExists = editor::EditorSubsystem::getSubsystem<AssetPaths>().findLooseFile( assetID ).has_value();
        return bExists ? makeOperationPath( assetID ) : nullopt;
    }

    optional<AbsolutePath> EditorAssetFileCommands::makeOperationPath( string_view assetID )
    {
        return editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( assetID ).transform( &EditorAssetWriteKey::toWritablePath );
    }

    bool EditorAssetFileCommands::createFolder( const AbsolutePath& parentAbs, AbsolutePath& outFolderAbs )
    {
        if ( parentAbs.empty() )
            return false;
        outFolderAbs = EditorAssetFileCommandsInternal::makeUniquePath( parentAbs, "new_folder", "" );
        if ( FileUtil::ensureFolderExists( outFolderAbs ).has_value() )
            return true;
        SW_LOG_ERROR_ID( "EditorAssetFileCommands.CouldNotCreateFolder", "Could not create the folder '%#'", outFolderAbs.str() );
        return false;
    }

    bool EditorAssetFileCommands::createAsset( const AbsolutePath& folderAbs, const EditorNewAssetTemplate& assetTemplate, AbsolutePath& outAssetAbs )
    {
        if ( folderAbs.empty() )
            return false;
        string text;
        if ( assetTemplate._pfnSourcePath == nullptr )
        {
            StringBuilder<>::appendFormatTo( text, assetTemplate._pText, assetTemplate._formatVersion );
        }
        else
        {
            const EngineDefaultAssets* pAssets = editor::EditorSubsystem::findSubsystem<const EngineDefaultAssets>();
            if ( pAssets == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorAssetFileCommands.EngineDefaultAssetsNot", "Engine default assets are not loaded - the new asset template has no source" );
                return false;
            }
            const DataPath& sourcePath = assetTemplate._pfnSourcePath( *pAssets );
            if ( AssetIO::readTextAssetOrLog( AssetID{ sourcePath.get() }, "새 에셋 견본", text ) == false )
                return false;
        }
        outAssetAbs = EditorAssetFileCommandsInternal::makeUniquePath( folderAbs, assetTemplate._pStem, assetTemplate._suffix );
        if ( assetTemplate._pNameAttribute != nullptr )
        {
            string uniqueStem;
            string uniqueSuffix;
            splitAssetName( PathUtil::getFileNamePart( outAssetAbs.str() ), uniqueStem, uniqueSuffix );
            StringBuilder<constant::buffer::kMax256> nameAttribute; // 파일에 쓰는 이름이라 자르지 않는다
            nameAttribute.appendFormat( "name=\"%#\"", uniqueStem );
            (void)EditorAssetFileCommandsInternal::replaceReference( text, assetTemplate._pNameAttribute, nameAttribute.view() ); // 이름 속성이 없으면 템플릿 이름 그대로다
        }
        // 틀은 그 자신의 정체성(`.meta` 의 GUID)을 가진 에셋이다 — 새 에셋은 새 GUID 를 받는다.
        const AssetWriteResult written = AssetWriter{ AssetWriteBaseline::None }.writeText( outAssetAbs, text );
        if ( EditorAssetFileCommandsInternal::finishNewAsset( outAssetAbs, written == AssetWriteResult::Written ) == false )
            return false;
        SW_LOG_INFO_ID( "Asset.Created", "Created '%#'", editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( outAssetAbs ) );
        return true;
    }

    bool EditorAssetFileCommands::duplicateAsset( const AbsolutePath& sourceAbs, AbsolutePath& outAssetAbs )
    {
        // 없는 원본이면 이름 잡기가 그 자리(원본 이름)를 빈 파일로 잡는다 — 먼저 거절한다.
        if ( FileUtil::isRegularFile( sourceAbs ) == false )
        {
            SW_LOG_ERROR_ID( "EditorAssetFileCommands.DuplicateSourceMissing", "Not duplicated - '%#' is not a file", sourceAbs.str() );
            return false;
        }
        string stem;
        string suffix;
        splitAssetName( PathUtil::getFileNamePart( sourceAbs.str() ), stem, suffix );
        outAssetAbs = EditorAssetFileCommandsInternal::makeUniquePath( sourceAbs.getParent(), stem, suffix );
        // 복제는 새 에셋이다 — 곁의 .meta 를 베끼지 않고 새 GUID 로 쓴다(겹친 GUID 는 참조를 엉뚱한 쪽으로 푼다).
        return EditorAssetFileCommandsInternal::finishNewAsset( outAssetAbs, FileUtil::copyFile( sourceAbs, outAssetAbs ).has_value() );
    }

    bool EditorAssetFileCommands::planAssetMoves( const vector<EditorAssetMove>& listMove, const EditorAssetIndex& index, EditorAssetMovePlan& outPlan )
    {
        outPlan = EditorAssetMovePlan{};
        if ( listMove.empty() )
        {
            outPlan._failure = "nothing to move";
            return false;
        }
        // 플레이 중에는 옮기지 않는다 — 편집 씬은 롤백 스냅샷(바이트 · 조립 기록)에 있어 새 id 로 바꿔 끼울 수 없고, Stop 이 옛 id 를 되돌려 다음 저장이 그것을 쓴다.
        if ( EditorPlaySessionSubsystem::getLiveState().isStopped() == false )
        {
            outPlan._failure = "stop playing first - the edited scene is in the play snapshot";
            return false;
        }
        if ( index.isReady() == false )
        {
            outPlan._failure = "the reference index is still building - try again in a moment";
            return false;
        }
        if ( EditorAssetFileCommandsInternal::isImportBusy() )
        {
            outPlan._failure = "an asset import is running - try again when it finishes";
            return false;
        }
        const AssetPaths& assetPaths = editor::EditorSubsystem::getSubsystem<AssetPaths>();
        // 옮기기마다 계획한 id 목록을 훑지 않는다(폴더를 옮기면 옮기는 에셋 수의 제곱). 계획 목록의 순서는 그대로다.
        unordered_set<string>   uniqueOldID;
        unordered_set<string>   uniqueNewID;
        vector<EditorAssetMove> listWithImage = listMove;
        if ( EditorAssetFileCommandsInternal::appendModelImageMoves( listWithImage ) == false )
        {
            outPlan._failure = "could not list the images extracted from a moved model";
            return false;
        }
        const vector<EditorAssetMove> listExpanded = EditorAssetFileCommandsInternal::appendSidecarMoves( listWithImage );
        for ( const EditorAssetMove& move : listExpanded )
        {
            EditorAssetMove normalized{ move };
            const string    oldID          = assetPaths.toAssetID( normalized._sourceAbs );
            const string    newID          = assetPaths.toAssetID( normalized._destinationAbs );
            const bool      bBothInContent = oldID.empty() == false && newID.empty() == false;
            if ( bBothInContent == false || oldID == newID )
            {
                EditorAssetFileCommandsInternal::setFailure( outPlan, "'%#' cannot move to '%#' (outside the content tree or the same place)", normalized._sourceAbs.str(), normalized._destinationAbs.str() );
                return false;
            }
            if ( EditorAssetFileCommandsInternal::isValidAssetName( PathUtil::getFileNamePart( normalized._destinationAbs.str() ) ) == false )
            {
                EditorAssetFileCommandsInternal::setFailure( outPlan, "'%#' is not a resource name - use lowercase letters, digits, '_', '-' and '.'", PathUtil::getFileNamePart( normalized._destinationAbs.str() ) );
                return false;
            }
            if ( FileUtil::exists( normalized._destinationAbs ) || uniqueOldID.insert( oldID ).second == false )
            {
                EditorAssetFileCommandsInternal::setFailure( outPlan, "'%#' already exists or is moved twice - nothing was moved", newID );
                return false;
            }
            if ( uniqueNewID.insert( newID ).second == false )
            {
                EditorAssetFileCommandsInternal::setFailure( outPlan, "two assets would move to '%#' - nothing was moved", newID );
                return false;
            }
            normalized._oldID = oldID;
            normalized._newID = newID;
            if ( AssetMeta::isSidecarPath( oldID ) == false )
                ++outPlan._assetCount;
            outPlan._listMove.push_back( std::move( normalized ) );
        }
        // 고치는 규칙은 커밋 전 검사 · move-asset · 참조 검사와 같은 칸 목록이다 — 글을 찾아 바꾸지 않고 경로 칸의 값만 바꾼다. 목록이 없으면 옮기지 않는다(고치지 못한 참조를 남기지 않게).
        AssetReferenceFields params;
        if ( params.load( ProcessRoots::get()._project ) == false )
        {
            EditorAssetFileCommandsInternal::setFailure( outPlan, "could not read %#", AssetReferenceFields::kConfigFile );
            return false;
        }
        vector<EditorAssetFileCommandsInternal::PreparedRewrite> listRewrite;
        if ( EditorAssetFileCommandsInternal::prepareRewrites( params, index, outPlan, listRewrite ) == false )
            return false;
        if ( outPlan._listUnfixedReferrer.empty() == false )
        {
            EditorAssetFileCommandsInternal::setFailure( outPlan, "%# file(s) name a moved asset outside a path field of %# (first: '%#') - fix them or declare the field as an AssetPath PROPERTY, nothing was moved",
                                                         outPlan._listUnfixedReferrer.size(), AssetReferenceFields::kGeneratedFile, outPlan._listUnfixedReferrer.front() );
            return false;
        }
        // 옮기는 파일과 고칠 참조 파일이 읽기 전용(잠그지 않음)이면 옮기지 않는다 — 저장 · 삭제와 같은 확인이다. 옮기는 참조자의 새 자리는 아직 없고 그 원본을 옮기는 쪽에서 본다.
        for ( const EditorAssetMove& move : outPlan._listMove )
        {
            if ( EditorAssetFileCommandsInternal::rejectReadOnly( move._sourceAbs, outPlan ) )
                return false;
        }
        for ( const EditorAssetFileCommandsInternal::PreparedRewrite& rewrite : listRewrite )
        {
            if ( EditorAssetFileCommandsInternal::rejectReadOnly( rewrite._referrerAbs, outPlan ) )
                return false;
        }
        // 미저장 참조 문서는 옛 id 를 들고 있다 — 고친 디스크 글을 다음 저장이 덮지 않게 먼저 저장을 요구한다(감사 P0-4).
        vector<EditorOpenDocument> listOpen;
        EditorAssetFileCommandsInternal::collectOpenDocuments( listOpen );
        const optional<string> dirtyReferrer = findDirtyReferrerDocument( outPlan, listOpen );
        if ( dirtyReferrer.has_value() )
        {
            EditorAssetFileCommandsInternal::setFailure( outPlan, "'%#' has unsaved edits and names a moved asset - save it first, nothing was moved", *dirtyReferrer );
            return false;
        }
        return true;
    }

    optional<string> EditorAssetFileCommands::findDirtyReferrerDocument( const EditorAssetMovePlan& plan, const vector<EditorOpenDocument>& listOpen )
    {
        for ( const EditorOpenDocument& document : listOpen )
        {
            const bool bReferrer    = VectorUtil::contains( plan._listReferrerID, document._assetID ) || VectorUtil::contains( plan._listUnfixedReferrer, document._assetID );
            const bool bStaysBehind = document._bFollowsMove == false && VectorUtil::containsBy<&EditorAssetMove::_oldID>( plan._listMove, document._assetID );
            const bool bBlocksMove  = document._bDirty && ( bReferrer || bStaysBehind || EditorAssetFileCommandsInternal::hasMovedReference( document._unsavedText, plan ) );
            if ( bBlocksMove )
                return document._assetID;
        }
        return nullopt;
    }

    optional<string> EditorAssetFileCommands::findOpenDocumentAtOrUnder( string_view deletedID, const vector<EditorOpenDocument>& listOpen )
    {
        SW_ASSERT( deletedID.empty() == false );
        for ( const EditorOpenDocument& document : listOpen )
        {
            const string_view documentID = document._assetID;
            // 같은 id 이거나 지우는 폴더 아래(`<폴더 id>/…`)다 — `a/b` 가 `a/bc` 를 덮지 않게 경계의 `/` 를 본다.
            const bool bAtOrUnder = documentID == deletedID || ( documentID.size() > deletedID.size() && StringUtil::startsWith( documentID, deletedID ) && documentID[deletedID.size()] == '/' );
            if ( bAtOrUnder )
                return document._assetID;
        }
        return nullopt;
    }

    bool EditorAssetFileCommands::applyAssetMoves( const vector<EditorAssetMove>& listMove, EditorAssetIndex& inoutIndex, EditorAssetMovePlan& outPlan )
    {
        // 계획을 다시 세운다 — 미리보기와 적용 사이(확인 대화상자)에 파일이 바뀌었을 수 있다. 쓸 글은 모두 미리 만들고 나서 디스크를 바꾼다.
        if ( planAssetMoves( listMove, inoutIndex, outPlan ) == false )
        {
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.NothingMoved", "Nothing was moved - %#", outPlan._failure );
            return false;
        }
        AssetReferenceFields params;
        if ( params.load( ProcessRoots::get()._project ) == false )
            return false;
        EditorAssetMovePlan                                      rewritePlan = outPlan;
        vector<EditorAssetFileCommandsInternal::PreparedRewrite> listRewrite;
        rewritePlan._listReferrerID.clear();
        rewritePlan._listOutsideDomain.clear();
        if ( EditorAssetFileCommandsInternal::prepareRewrites( params, inoutIndex, rewritePlan, listRewrite ) == false || rewritePlan._listUnfixedReferrer.empty() == false )
        {
            outPlan._failure = rewritePlan._failure.empty() ? string( "a referencing file changed while moving" ) : rewritePlan._failure;
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.NothingMoved", "Nothing was moved - %#", outPlan._failure );
            return false;
        }
        // 원본 곁 `.meta` 도 같은 트랜잭션으로 쓴다(참조 글 뒤에 붙인다 — 고친 참조 파일 수에는 세지 않는다).
        const size_t referrerRewriteCount = listRewrite.size();
        if ( EditorAssetFileCommandsInternal::prepareSidecarRewrites( outPlan, listRewrite ) == false )
        {
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.NothingMoved", "Nothing was moved - %#", outPlan._failure );
            return false;
        }

        // 파일 옮기기(①)와 참조 글 쓰기(②)를 디스크 저널 하나로 묶는다. 도중에 지면 여기서, 에디터가 죽으면 다음 기동이 저널을 거꾸로 되돌린다
        // (`EditorFileTransaction` — 복사와 지우기 사이에 멈춰 같은 GUID 를 든 두 벌이 남거나 옮긴 파일의 참조 글이 옛 경로로 남지 않는다).
        AssetWriter           writer{ AssetWriteBaseline::Captured }; // 트랜잭션보다 먼저 만든다 — 되돌리기가 이 쓰기 문의 기준을 다시 적는다(`writeFile`)
        EditorFileTransaction transaction{ EditorFileTransaction::getDefaultJournalRoot(), "move assets" };
        bool                  bFailed = transaction.begin() == false;
        if ( bFailed )
            outPlan._failure = "could not start the file journal";

        // ① 파일을 옮긴다.
        for ( size_t movedCount = 0; bFailed == false && movedCount < outPlan._listMove.size(); ++movedCount )
        {
            const EditorAssetMove& move = outPlan._listMove[movedCount];
            if ( transaction.move( move._sourceAbs, move._destinationAbs ) )
                continue;
            bFailed = true;
            EditorAssetFileCommandsInternal::setFailure( outPlan, "could not move '%#' (locked or read-only?)", move._oldID );
        }

        // ② 참조 파일을 쓴다.
        for ( size_t writtenCount = 0; bFailed == false && writtenCount < listRewrite.size(); ++writtenCount )
        {
            const EditorAssetFileCommandsInternal::PreparedRewrite& rewrite = listRewrite[writtenCount];
            writer.captureLoaded( rewrite._referrerAbs, rewrite._originalHash );
            if ( transaction.writeFile( writer, rewrite._referrerAbs, [&]
            { return writer.writeText( rewrite._referrerAbs, rewrite._rewrittenText ); } ) )
                continue;
            bFailed = true;
            EditorAssetFileCommandsInternal::setFailure( outPlan, "could not write the referencing file '%#' (locked, read-only or changed on disk?)", rewrite._referrerID );
        }
        // 저널을 열지 못했으면 디스크는 그대로다. 되돌리지 못한 경로는 `finish` 가 오류로 남긴다(저널이 남아 다음 기동이 다시 되돌린다).
        using Finish          = EditorFileTransaction::FinishResult;
        const Finish finished = transaction.isOpen() ? transaction.finish( bFailed == false ) : Finish::RolledBack;
        if ( bFailed == false && finished != Finish::Committed )
            outPlan._failure = "could not finish the file journal - the move was rolled back";
        if ( finished != Finish::Committed )
        {
            if ( finished == Finish::RolledBack )
                SW_LOG_WARNING_ID( "EditorAssetFileCommands.MoveRolledBack", "Move rolled back - %#. Nothing changed on disk", outPlan._failure );
            else
                SW_LOG_ERROR_ID( "EditorAssetFileCommands.MoveIncomplete", "Move failed (%#) and some files could not be put back - see EditorFileTransaction.RollbackIncomplete", outPlan._failure );
            EditorNotificationSubsystem* const pNotifications = editor::EditorSubsystem::findSubsystem<EditorNotificationSubsystem>();
            if ( pNotifications != nullptr )
                pNotifications->push( { "Move failed", outPlan._failure, finished == Finish::RolledBack ? NotificationType::Warning : NotificationType::Error } );
            inoutIndex.applyChanges( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), EditorAssetFileCommandsInternal::collectMovedIDs( outPlan ) );
            return false;
        }

        // 옮긴 파일(옛 id 빠짐 · 새 id 생김)과 글을 고친 참조자만 다시 읽는다 — 다른 파일은 그대로다(색인이 대상의 있음을 물을 때 본다).
        vector<string> listChanged = EditorAssetFileCommandsInternal::collectMovedIDs( outPlan );
        for ( const EditorAssetFileCommandsInternal::PreparedRewrite& rewrite : listRewrite )
        {
            if ( rewrite._bConfig == false ) // 설정 파일은 에셋 색인의 줄이 아니다(설정 감시가 다시 읽는다)
                listChanged.push_back( rewrite._referrerID );
        }
        inoutIndex.applyChanges( editor::EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath(), listChanged );
        // 실행 중 GUID 색인도 새 자리를 안다 — 살아 있는 참조(`AssetRef<T>`)를 새 경로로 다시 넣을 때 GUID 를 잃지 않는다(`.meta` 는 색인의 줄이 아니라 false 다).
        for ( const EditorAssetMove& move : outPlan._listMove )
        {
            (void)AssetIndex::move( move._oldID, move._newID );
        }
        outPlan._fixedFileCount                    = static_cast<uint32>( referrerRewriteCount );
        EditorAssetPathSubsystem* const pAssetPath = editor::EditorSubsystem::findSubsystem<EditorAssetPathSubsystem>();
        if ( pAssetPath != nullptr )
        {
            // 열린 문서 · 씬 · 포커스 · 선택이 새 id 를 따르고, 깨끗한 참조 문서는 고친 글을 다시 읽는다. `.meta`(`referrerRewriteCount` 뒤)는 문서가 아니다.
            EditorAssetMoveEvent event{};
            event._listMove.reserve( outPlan._listMove.size() );
            for ( const EditorAssetMove& move : outPlan._listMove )
            {
                event._listMove.push_back( EditorAssetMoveEvent::IDMove{ move._oldID, move._newID } );
            }
            event._listRewrittenID.reserve( referrerRewriteCount );
            for ( size_t index = 0; index < referrerRewriteCount; ++index )
            {
                if ( listRewrite[index]._bConfig == false )
                    event._listRewrittenID.push_back( listRewrite[index]._referrerID );
            }
            pAssetPath->notifyAssetsMoved( event );
        }
        if ( outPlan._assetCount == 1 )
        {
            SW_LOG_INFO_ID( "Asset.Moved", "Moved '%#' to '%#' and fixed %# referencing file(s)", outPlan._listMove.front()._oldID, outPlan._listMove.front()._newID, outPlan._fixedFileCount );
        }
        else
        {
            SW_LOG_INFO_ID( "Asset.MovedSet", "Moved %# asset(s) (first '%#' to '%#') and fixed %# referencing file(s)", outPlan._assetCount, outPlan._listMove.front()._oldID,
                            outPlan._listMove.front()._newID, outPlan._fixedFileCount );
        }
        return true;
    }

    expected<vector<EditorAssetMove>> EditorAssetFileCommands::collectFolderMoves( const AbsolutePath& sourceFolderAbs, const AbsolutePath& destinationParentAbs )
    {
        const AbsolutePath& source      = sourceFolderAbs;
        const AbsolutePath  destination = destinationParentAbs.join( PathUtil::getFileNamePart( source.str() ) );
        if ( FileUtil::isFolder( source ) == false )
            return unexpected( Error{ Error::Type::NotFound, "not a folder", source.str() } );
        // 폴더를 자기 안으로 옮기면 끝없이 깊어진다
        if ( PathUtil::isPathUnderRoot( source.str(), destination.str(), RootInclusion::IncludeRoot ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "a folder cannot move into itself", PathUtil::getFileNamePart( source.str() ) } );
        if ( FileUtil::exists( destination ) )
            return unexpected( Error{ Error::Type::AlreadyExists, "the destination already exists - nothing was moved", destination.str() } );
        vector<AbsolutePath> listFile;
        if ( FileUtil::collectFiles( source, "", listFile, ScanDepth::Recursive ) == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "could not list the folder", source.str() } );
        vector<EditorAssetMove> listMove;
        for ( const AbsolutePath& fileAbs : listFile )
        {
            listMove.push_back( EditorAssetMove{ fileAbs, destination.join( string_view( fileAbs.str() ).substr( source.str().size() ) ) } );
        }
        if ( listMove.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the folder is empty - nothing to move", PathUtil::getFileNamePart( source.str() ) } );
        return listMove;
    }

    bool EditorAssetFileCommands::moveAsset( const AbsolutePath& sourceAbs, const AbsolutePath& destinationAbs, EditorAssetIndex& inoutIndex, uint32& outFixedFileCount )
    {
        outFixedFileCount = 0;
        EditorAssetMovePlan plan;
        if ( applyAssetMoves( {
                                  EditorAssetMove{ sourceAbs, destinationAbs }
        },
                              inoutIndex, plan ) == false )
            return false; // 이유는 applyAssetMoves 가 알렸다(옮기기 전 거절 · 되돌림 · 되돌리지 못한 목록)
        outFixedFileCount = plan._fixedFileCount;
        return true;
    }

    bool EditorAssetFileCommands::deleteAsset( const AbsolutePath& absolutePath, AssetDeleteMode mode )
    {
        if ( absolutePath.empty() || EditorAssetFileCommandsInternal::rejectDelete( absolutePath ) )
            return false;
        // 휴지통을 쓸 수 없는 곳(Linux 에서 홈을 모를 때)은 지운다.
        if ( mode == AssetDeleteMode::RecycleBin && PlatformFileUtil::hasRecycleBin() )
        {
            // 에셋과 곁의 정체성 서술(.meta)을 한 번에 보낸다. 휴지통에서 되살리면 둘이 함께 온다.
            const AbsolutePath   metaPath = AssetMeta::makePath( absolutePath );
            vector<AbsolutePath> listPath{ absolutePath };
            if ( FileUtil::isRegularFile( metaPath ) )
                listPath.push_back( metaPath );
            if ( FileUtil::moveToRecycleBin( listPath ).has_value() )
            {
                SW_LOG_INFO_ID( "Asset.Recycled", "Moved '%#' to the recycle bin", editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( absolutePath ) );
                return true;
            }
            SW_LOG_ERROR_ID( "EditorAssetFileCommands.CouldNotMoveRecycle", "Could not move '%#' to the recycle bin - it is kept", absolutePath.str() );
            EditorAssetFileCommandsInternal::notifyDeleteFailed( absolutePath, "not moved to the recycle bin, the file is kept" );
            return false;
        }

        if ( FileUtil::removeFile( absolutePath ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorAssetFileCommands.CouldNotDelete", "Could not delete '%#' - it is kept", absolutePath.str() );
            EditorAssetFileCommandsInternal::notifyDeleteFailed( absolutePath, "could not be deleted, the file is kept" );
            return false;
        }
        // .meta 는 에셋이 실제로 지워진 뒤에만 지운다 — 남은 에셋에서 정체성을 떼면 다음에 새 GUID 를 받아 가리키던 참조가 끊긴다.
        const AbsolutePath metaPath = AssetMeta::makePath( absolutePath );
        if ( FileUtil::isRegularFile( metaPath ) && FileUtil::removeFile( metaPath ).has_value() == false )
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.DeletedButMetaKept", "Deleted '%#' but its .meta could not be removed - delete it too (asset-ids reports it)", absolutePath.str() );
        return true;
    }

    bool EditorAssetFileCommands::replaceAssetContent( const AbsolutePath& targetAbs, const AbsolutePath& newContentAbs )
    {
        const string       assetID = editor::EditorSubsystem::getSubsystem<AssetPaths>().toAssetID( targetAbs );
        AssetIdentityRules rules;
        if ( assetID.empty() )
        {
            SW_LOG_ERROR_ID( "EditorAssetFileCommands.ReplaceOutsideContent", "'%#' is outside the content tree - only an asset has an identity to keep", string( targetAbs.str() ) );
            return false;
        }
        if ( EditorAssetFileCommandsInternal::loadIdentityRules( rules ) == false || AssetImportRules{ rules }.replaceContentKeepingIdentity( targetAbs, assetID, newContentAbs ) == false )
            return false;
        SW_LOG_INFO_ID( "Asset.ContentReplaced", "Replaced the content of '%#' and kept its asset GUID", assetID );
        return true;
    }

    expected<AbsolutePath, DevCommandFailure> EditorAssetFileCommands::readSourceFileArgument( const string& argument )
    {
        if ( AbsolutePath::isStrictAbsolute( argument ) )
            return DevCommandRegistrySubsystem::readDiskPathArgument( argument );
        const expected<string, DevCommandFailure> assetID = DevCommandRegistrySubsystem::readAssetArgument( argument );
        if ( assetID.has_value() == false )
            return DevCommandFailure::make( assetID.error() );
        const optional<AbsolutePath> diskPath = findOperationPath( *assetID );
        if ( diskPath.has_value() == false || FileUtil::isRegularFile( *diskPath ) == false )
            return DevCommandFailure::makeFormat( "no resource '%#'", argument );
        return *diskPath;
    }

    uint32 EditorAssetFileCommands::importFiles( const AbsolutePath& destinationFolderAbs, const vector<AbsolutePath>& listSourcePath )
    {
        if ( destinationFolderAbs.empty() )
        {
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.ImportCancelledNoDestination", "Import cancelled — no destination folder." );
            return 0;
        }

        uint32 copied{ 0 };
        for ( const AbsolutePath& sourcePath : listSourcePath )
        {
            if ( FileUtil::exists( sourcePath ) == false )
            {
                SW_LOG_WARNING_ID( "EditorAssetFileCommands.ImportSkippedMissing", "Import skipped (missing): %#", sourcePath.c_str() );
                continue;
            }

            // 에셋 id 는 소문자 규칙이라 파일 이름을 소문자로 담는다.
            const string       fileName  = PathUtil::normalizePath( PathUtil::getFileNamePart( sourcePath.str() ) ).str();
            const AbsolutePath plainPath = destinationFolderAbs.join( fileName );
            if ( sourcePath.isSamePath( plainPath ) )
            {
                SW_LOG_TRACE_ID( "EditorAssetFileCommands.AlreadyFolder", "Already in folder: %#", fileName.c_str() );
                continue;
            }

            // 이미 있는 애셋을 덮어쓰지 않는다. 같은 이름의 파일을 드롭해 폴더에 있던 것을 덮으면 아무 말 없이 사라지고,
            // 에디터의 임포트에는 되돌리기가 없으므로 그대로 잃는다. 빈 이름은 원자적으로 잡는다(`reserveUniquePath` - 고유 이름의 입구 하나).
            // 가져온 파일은 새 에셋이다(밖에서 든 머리는 이 프로젝트의 정체성이 아니다). 복사나 정체성 주기가 지면 잡은 자리를 지운다.
            const AbsolutePath destinationPath = FileUtil::reserveUniquePath( plainPath.removeExtension(), PathUtil::getExtension( fileName ), FileEntryType::File, EditorAssetFileCommandsInternal::kMaxUniqueSuffix, "_" );
            if ( EditorAssetFileCommandsInternal::finishNewAsset( destinationPath, destinationPath.empty() == false && FileUtil::copyFile( sourcePath, destinationPath ).has_value() ) == false )
            {
                SW_LOG_ERROR_ID( "EditorAssetFileCommands.FailedImport", "Failed to import: %#", sourcePath.c_str() );
                continue;
            }

            ++copied;
            SW_LOG_TRACE_ID( "EditorAssetFileCommands.Imported", "Imported: %# -> %#", sourcePath.c_str(), destinationPath.c_str() );
        }
        return copied;
    }

    bool EditorAssetFileCommands::showInFileExplorer( string_view absolutePath )
    {
        const string command = EditorAssetFileCommandsInternal::makeFileExplorerCommand( absolutePath );
        if ( command.empty() )
            return false;

        EditorAssetSubsystem& assets = editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>();
        assets.recordExplorerCommand( command );
        if ( assets.isExplorerDryRun() )
            return true;
        // 기다리지 않는다(Windows 는 셸 API, 리눅스는 분리 실행한 xdg-open). 알 수 있는 실패는 "열지 못했다" 뿐이다. `command` 는 기록 · 단언용 글이고 실행하지 않는다.
        if ( Process::showInFileManager( PathUtil::normalizeSeparators( absolutePath ) ) == false )
        {
            SW_LOG_WARNING_ID( "EditorAssetFileCommands.FailedOpenFileExplorer", "Failed to open file explorer: %#", command.c_str() );
            return false;
        }
        return true;
    }

    SW_AUTOMATION_WATCH( editorExplorerLaunchCount, "Editor.ExplorerLaunchCount", "Times the editor built a file explorer command (Show in Explorer, dry run included)",
                         &EditorAssetFileCommandsInternal::tryGetExplorerLaunchCount, Simulation );
    SW_AUTOMATION_WATCH( editorExplorerCommandWellFormed, "Editor.ExplorerCommandWellFormed",
                         "1 when the last file explorer command selects a quoted path using the platform separator (Windows: backslashes only)",
                         &EditorAssetFileCommandsInternal::tryGetExplorerCommandWellFormed, Simulation );
    SW_DEV_COMMAND( ExplorerDryRun, "explorer.dryRun", "explorer.dryRun <on|off>", "Record Show in Explorer commands without starting the file explorer",
                    &EditorAssetFileCommandsInternal::runExplorerDryRun );
    SW_DEV_COMMAND( NotifyReveal, "notify.reveal", "notify.reveal <absolute path>", "Push a toast with a Show in Explorer button for the path",
                    &EditorAssetFileCommandsInternal::runNotifyReveal );
} // namespace sw::editor
