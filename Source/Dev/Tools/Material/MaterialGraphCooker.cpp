#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphCooker.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"
#include "Dev/Tools/Cook/CookSourceRules.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/DevToolsAssetWriteKey.h"
#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphCookerInternal
        {
            static constexpr string_view kMaterialsSegment = "/materials/";
            static constexpr string_view kShaderSuffix     = ".hlsl";
            static constexpr uint32      kHashDigitCount   = 8;

            /**
             * @brief 디스크의 글이 @p text 와 다르면 씁니다. 처음 쓰는 생성 머티리얼은 곁 `.meta` 를 함께 받는다(`AssetIdentityRules::writeAssetText`).
             *        셰이더(.hlsl)는 글만 쓰고 정체성은 `ensureShaderIdentity` 가 준다 — 여기서 새 `.meta` 를 만들면 옛 해시 셰이더의 GUID 를 옮기지 못한다.
             */
            [[nodiscard]] static bool writeIfChanged( const optional<AbsolutePath>& diskPath, string_view assetID, string_view text, uint32* pOutWrittenCount )
            {
                if ( diskPath.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "MaterialGraph.GeneratedPathUnresolved", "Generated material graph file '%#' has no disk path", assetID );
                    return false;
                }
                bool              bWritten   = false;
                const string_view identityID = StringUtil::endsWith( assetID, kShaderSuffix ) ? string_view{} : assetID;
                if ( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules().writeAssetText( *diskPath, identityID, text, &bWritten ) == false )
                    return false; // 까닭은 쓰기가 남겼다
                if ( bWritten && pOutWrittenCount != nullptr )
                    ++*pOutWrittenCount;
                return true;
            }

            /** @brief 디스크의 글이 `writeIfChanged` 가 쓸 글과 같으면 true 입니다(줄 끝은 무시한다 — `writeAssetText` 의 비교). 없거나 읽지 못하면 다르다. */
            [[nodiscard]] static bool isCurrent( const optional<AbsolutePath>& diskPath, string_view text )
            {
                string existing;
                if ( diskPath.has_value() == false || FileUtil::readOptionalTextFile( *diskPath, existing ) != ReadResult::Read )
                    return false;
                return StringUtil::replace( existing, "\r", "" ) == text;
            }

            /** @brief 파일 이름이 같은 줄기의 해시 셰이더(`<줄기>_<16 진 8 자>.hlsl`)이면 true 입니다 — 줄기가 `a` 일 때 `a_b.hlsl` 을 지우지 않게 모양까지 본다. */
            [[nodiscard]] static bool isHashedShaderOfStem( string_view fileName, string_view stem )
            {
                const size_t expected = stem.size() + 1 + kHashDigitCount + kShaderSuffix.size();
                if ( fileName.size() != expected || StringUtil::startsWith( fileName, stem ) == false )
                    return false;
                if ( fileName[stem.size()] != '_' || StringUtil::endsWith( fileName, kShaderSuffix ) == false )
                    return false;
                return CharUtil::isLowerHexText( fileName.substr( stem.size() + 1, kHashDigitCount ) );
            }

            /** @brief 서술 파일 @p metaPath 를 읽어 @p outMeta 에 채우고 GUID 를 돌려줍니다. 읽거나 해석하지 못하면 nullopt 입니다(해석이 까닭을 남긴다). */
            [[nodiscard]] static optional<AssetGUID> readMetaGUID( const AbsolutePath& metaPath, AssetMeta& outMeta )
            {
                string metaText;
                return FileUtil::readTextFile( metaPath, metaText ).has_value() ? outMeta.parseXML( metaText, metaPath.str() ) : nullopt;
            }

            /**
             * @brief 옛 셰이더 곁의 서술(`.meta`)을 지금 셰이더로 옮깁니다 — 생성 셰이더의 정체성(GUID)은 해시 이름이 바뀌어도 그 그래프의 셰이더 하나로 남는다
             *        (생성 머티리얼이 `.meta` 를 지키는 것과 같은 규칙). 지금 셰이더에 서술이 이미 있으면 옛 것만 지운다.
             */
            static void moveStaleMeta( const AbsolutePath& staleShaderPath, const AbsolutePath& currentShaderPath )
            {
                const AbsolutePath staleMetaPath = AssetMeta::makePath( staleShaderPath );
                if ( FileUtil::exists( staleMetaPath ) == false )
                    return;
                const AbsolutePath currentMetaPath = AssetMeta::makePath( currentShaderPath );
                if ( FileUtil::exists( currentMetaPath ) == false )
                {
                    AssetMeta                 meta;
                    const optional<AssetGUID> guid = readMetaGUID( staleMetaPath, meta );
                    if ( guid.has_value() == false || AssetMeta::saveSidecar( currentShaderPath, *guid, meta._listImportOverride ) == false )
                    {
                        SW_LOG_WARNING_ID( "MaterialGraph.ShaderMetaNotCarried", "Could not carry '%#' to the new generated shader '%#' - it keeps a new identity", staleMetaPath.str(), currentShaderPath.str() );
                        return; // 옛 서술을 남겨 손으로 옮길 수 있게 한다
                    }
                }
                if ( FileUtil::removeFile( staleMetaPath ).has_value() == false )
                    SW_LOG_WARNING_ID( "MaterialGraph.StaleShaderNotRemoved", "Could not remove old generated shader '%#'", staleMetaPath.str() );
            }

            /** @brief 같은 줄기의 옛 해시 셰이더(@p currentShaderPath 말고)를 모읍니다. `writeGenerated` 는 폴더를 한 번만 훑고 그 목록을 `ensureShaderIdentity` · `removeStaleShaders` 에 나눠 준다. */
            static void collectStaleShaders( const optional<AbsolutePath>& folder, const MaterialGraphCooker& paths, string_view currentShaderPath, vector<AbsolutePath>& outListFile )
            {
                outListFile.clear();
                if ( folder.has_value() == false || FileUtil::isFolder( *folder ) == false )
                    return;
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( *folder, kShaderSuffix, listFile, ScanDepth::TopOnly ) == false )
                    return;
                const string currentName{ PathUtil::getFileNamePart( currentShaderPath ) };
                for ( AbsolutePath& filePath : listFile )
                {
                    const string fileName{ PathUtil::getFileNamePart( filePath.str() ) };
                    if ( fileName != currentName && isHashedShaderOfStem( fileName, paths._stem ) )
                        outListFile.push_back( std::move( filePath ) );
                }
            }

            /**
             * @brief 지금 셰이더 @p shaderPath 의 정체성을 세웁니다 — 생성 머티리얼이 그것을 GUID 로 가리키므로 머티리얼 글보다 먼저다. 옛 셰이더의 서술을 옮기고(`moveStaleMeta`), 옮길 것이 없으면 새로 준다.
             * @details 미리보기(작업 도메인)의 셰이더는 정체성을 갖지 않는다 — 머티리얼은 경로로 가리킨다.
             */
            [[nodiscard]] static bool ensureShaderIdentity( const vector<AbsolutePath>& listStale, const optional<AbsolutePath>& diskPath, string_view shaderPath )
            {
                if ( AssetPaths::isScratchAssetID( shaderPath ) || AssetIndex::resolveGUID( shaderPath ).has_value() )
                    return true;
                if ( diskPath.has_value() == false )
                    return true; // 디스크 자리가 없으면 쓰기가 이미 오류를 남겼다
                for ( const AbsolutePath& stalePath : listStale )
                {
                    moveStaleMeta( stalePath, *diskPath );
                }
                AssetMeta          meta;
                const AbsolutePath metaPath = AssetMeta::makePath( *diskPath );
                if ( FileUtil::exists( metaPath ) )
                {
                    const optional<AssetGUID> guid = readMetaGUID( metaPath, meta );
                    if ( guid.has_value() == false )
                        return false; // 서술이 까닭을 남겼다
                    AssetIndex::record( *guid, shaderPath );
                    return true;
                }
                AssetIdentityRules rules;
                return AssetIdentityProjectRules::load( ProcessRoots::get()._project, rules ) && AssetImportRules{ rules }.assignNewIdentity( *diskPath, shaderPath );
            }

            /** @brief 같은 줄기의 옛 해시 셰이더를 지웁니다. 남겨 두면 그 내용을 아무도 안 쓰는데 쿠킹 입력과 저장소에 쌓인다. 곁의 서술은 지금 셰이더로 옮긴다(`moveStaleMeta`). */
            static void removeStaleShaders( const vector<AbsolutePath>& listStale, string_view currentShaderPath )
            {
                const string currentName{ PathUtil::getFileNamePart( currentShaderPath ) };
                for ( const AbsolutePath& filePath : listStale )
                {
                    moveStaleMeta( filePath, filePath.getParent().join( currentName ) );
                    if ( FileUtil::removeFile( filePath ).has_value() == false )
                        SW_LOG_WARNING_ID( "MaterialGraph.StaleShaderNotRemoved", "Could not remove old generated shader '%#'", filePath.str() );
                }
            }

            /**
             * @brief 생성물을 셰이더 쿠킹 없이 다시 쓰거나(`--refresh-material-graphs`) 낡았는지만 보는(`--check-material-graphs`) 헤드리스 작업을 부를지입니다.
             * @details 쿠킹(`--cook-shaders`)도 시작할 때 다시 쓰지만 `-cooked-dir` 와 전체 컴파일이 따라온다. 그래프를 고친 뒤 생성물만 맞추는 길이다(언리얼 커맨드릿의 `-run=` 과 같은 자리).
             */
            static bool isCommandletRequested( const CommandLine& commandLine )
            {
                return commandLine.isFlagGiven( DevToolsArguments::kRefreshMaterialGraphs ) || commandLine.isFlagGiven( DevToolsArguments::kCheckMaterialGraphs );
            }

            /** @brief 위 헤드리스 작업의 몸통입니다. */
            static bool runCommandlet( CommandletRegistration::Context& context )
            {
                const WriteMode   mode         = context._commandLine.isFlagGiven( DevToolsArguments::kCheckMaterialGraphs ) ? WriteMode::CheckOnly : WriteMode::Apply;
                const AssetPaths& assetPaths   = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
                uint32            changedCount = 0;
                const bool        bCompiled    = MaterialGraphCooker::cookAll( assetPaths, assetPaths.getRootFolderPath(), mode, &changedCount );
                if ( mode == WriteMode::Apply )
                {
                    SW_LOG_INFO_ID( "MaterialGraph.Refreshed", "Material graphs refreshed: %# file(s) written", changedCount );
                    return bCompiled;
                }
                SW_LOG_INFO_ID( "MaterialGraph.Checked", "Material graphs checked: %# stale graph(s)", changedCount );
                return bCompiled && changedCount == 0;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( CommandletRegistration, materialGraphs, "MaterialGraphs", CommandletPriority::kMaterialGraphs, EngineSubsystemHost::kClient, ModuleOpenMode::Direct, CommandletContent::Source, &MaterialGraphCookerInternal::isCommandletRequested, &MaterialGraphCookerInternal::runCommandlet );

    bool MaterialGraphCooker::tryMakeGeneratedPaths( string_view graphID, MaterialGraphCooker& outPaths )
    {
        using Internal          = MaterialGraphCookerInternal;
        const size_t segment    = graphID.find( Internal::kMaterialsSegment );
        const bool   bGraphFile = StringUtil::endsWith( graphID, MaterialGraphDef::kExtension, TextCase::IgnoreCase );
        if ( segment == string_view::npos || bGraphFile == false )
        {
            SW_LOG_ERROR_ID( "MaterialGraph.PathNotInMaterials", "Material graph '%#' must be a %# file under a materials folder - the generated shader and material are placed from that path", graphID, MaterialGraphDef::kExtension );
            return false;
        }
        const string_view domain   = graphID.substr( 0, segment );
        const size_t      start    = segment + Internal::kMaterialsSegment.size();
        const string_view relative = graphID.substr( start, graphID.size() - start - MaterialGraphDef::kExtension.size() );
        outPaths._shadersFolder    = string{ domain };
        outPaths._shadersFolder.append( "/shaders/material_graph" );
        outPaths._stem = string{ relative };
        for ( utf8& c : outPaths._stem )
        {
            if ( c == '/' )
                c = '_';
        }
        outPaths._materialPath = string{ graphID.substr( 0, graphID.size() - MaterialGraphDef::kExtension.size() ) };
        outPaths._materialPath.append( kGeneratedMaterialSuffix );
        return true;
    }

    bool MaterialGraphCooker::claimStem( unordered_map<string, string>& inoutMapStemOwner, const MaterialGraphCooker& paths, string_view graphID )
    {
        string stemKey = paths._shadersFolder;
        stemKey.append( "/" ).append( paths._stem );
        const auto [ownerIt, bClaimed] = inoutMapStemOwner.emplace( std::move( stemKey ), string{ graphID } );
        if ( bClaimed || ownerIt->second == graphID )
            return true;
        SW_LOG_ERROR_ID( "MaterialGraph.GeneratedStemCollision", "머티리얼 그래프 '%#' 와 '%#' 가 같은 생성 셰이더 줄기 '%#' 를 쓴다 - 서로의 셰이더를 지우게 되므로 한쪽 이름을 바꾼다", ownerIt->second, graphID,
                         paths._stem );
        return false;
    }

    MaterialGraphCooker MaterialGraphCooker::makePreviewPaths( const MaterialGraphCooker& paths )
    {
        // 미리보기는 모든 도메인의 그래프가 scratch 폴더 하나를 같이 쓴다. 줄기만 쓰면 `game/a/materials/x` 와 `game/b/materials/x`(또는 `a/b` 와 `a_b`)가
        // 같은 줄기를 받아 한쪽 미리보기가 다른 쪽 셰이더를 옛 것으로 지운다(`removeStaleShaders`). 그래프 경로의 해시를 붙여 그래프마다 줄기를 따로 둔다.
        StringBuilder<constant::buffer::kMax32> graphHash;
        graphHash.appendFormat( "%016x", Hash::compute( paths._materialPath, TextCase::Exact ) );
        MaterialGraphCooker preview;
        preview._shadersFolder = string{ AssetPaths::getDomainName( AssetDomainRole::Scratch ) };
        preview._shadersFolder.append( "/shaders/material_graph" );
        preview._stem = paths._stem;
        preview._stem.append( "_" ).append( graphHash.view() );
        preview._materialPath = string{ AssetPaths::getDomainName( AssetDomainRole::Scratch ) };
        preview._materialPath.append( "/materials/material_graph/" ).append( preview._stem ).append( ".preview.material" );
        return preview;
    }

    string MaterialGraphCooker::makeShaderPath( const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result )
    {
        StringBuilder<constant::buffer::kMax16> hash;
        hash.appendFormat( "%08x", result._contentHash );
        string path = paths._shadersFolder;
        path.append( "/" ).append( paths._stem ).append( "_" ).append( hash.view() ).append( MaterialGraphCookerInternal::kShaderSuffix );
        return path;
    }

    optional<AbsolutePath> MaterialGraphCooker::openForWrite( const AssetPaths& assetPaths, string_view assetID )
    {
        return assetPaths.toDiskPath( assetID ).transform( &DevToolsAssetWriteKey::toWritablePath );
    }

    bool MaterialGraphCooker::writeGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result, uint32* pOutWrittenCount )
    {
        using Internal          = MaterialGraphCookerInternal;
        const string shaderPath = makeShaderPath( paths, result );
        // 셰이더를 먼저 쓴다 — 머티리얼이 가리키는 파일이 늘 있어야 감시가 먼저 머티리얼을 다시 읽어도 컴파일이 된다.
        const optional<AbsolutePath> shaderDiskPath = openForWrite( assetPaths, shaderPath );
        const optional<AbsolutePath> shadersFolder  = openForWrite( assetPaths, paths._shadersFolder );
        if ( Internal::writeIfChanged( shaderDiskPath, shaderPath, result._hlsl, pOutWrittenCount ) == false )
            return false;
        vector<AbsolutePath> listStale;
        Internal::collectStaleShaders( shadersFolder, paths, shaderPath, listStale );
        if ( Internal::ensureShaderIdentity( listStale, shaderDiskPath, shaderPath ) == false )
            return false;
        const string materialText = MaterialGraphCompileResult::makeMaterialText( result, paths._stem, shaderPath, graphID );
        if ( Internal::writeIfChanged( openForWrite( assetPaths, paths._materialPath ), paths._materialPath, materialText, pOutWrittenCount ) == false )
            return false;
        Internal::removeStaleShaders( listStale, shaderPath );
        return true;
    }

    bool MaterialGraphCooker::validateGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result )
    {
        using Internal                    = MaterialGraphCookerInternal;
        const string         shaderPath   = makeShaderPath( paths, result );
        const string         materialText = MaterialGraphCompileResult::makeMaterialText( result, paths._stem, shaderPath, graphID );
        vector<AbsolutePath> listStale;
        Internal::collectStaleShaders( openForWrite( assetPaths, paths._shadersFolder ), paths, shaderPath, listStale );
        // shortcut: 정체성(셰이더 곁 .meta, .meta 없는 .gen.material 에 쓰기 모드가 붙일 GUID)은 보지 않는다, 그 누락이 실제로 커밋되면 `ensureShaderIdentity` 의 판정을 여기서도 부른다.
        const bool bCurrent = listStale.empty() && Internal::isCurrent( openForWrite( assetPaths, shaderPath ), result._hlsl ) &&
                              Internal::isCurrent( openForWrite( assetPaths, paths._materialPath ), materialText );
        if ( bCurrent == false )
            SW_LOG_ERROR_ID( "MaterialGraph.GeneratedStale", "%#: generated files do not match the graph - run App --refresh-material-graphs -unattended and commit them", graphID );
        return bCurrent;
    }

    bool MaterialGraphCooker::cookGraph( const AssetPaths& assetPaths, const MaterialGraphNodeLibrary& types, string_view graphID, WriteMode mode, unordered_map<string, string>& inoutMapStemOwner, uint32* pOutChangedCount )
    {
        MaterialGraphDef graph;
        if ( graph.loadFromAsset( AssetID{ graphID } ) == false )
            return false;
        if ( MaterialGraphCompileResult::isSubgraph( graph, types ) )
            return true; // 쓰는 그래프를 컴파일할 때 함께 검사된다
        MaterialGraphCooker paths;
        if ( tryMakeGeneratedPaths( graphID, paths ) == false || claimStem( inoutMapStemOwner, paths, graphID ) == false )
            return false;
        MaterialGraphCompileResult result;
        if ( MaterialGraphCompileResult::compile( graph, types, graphID, result ) == false )
        {
            for ( const MaterialGraphIssue& issue : result._listIssue )
            {
                SW_LOG_ERROR_ID( "MaterialGraph.CompileFailed", "%#: node '%#': [%#] %#", graphID, issue._nodeName, issue._id, issue._message );
            }
            return false;
        }
        if ( mode == WriteMode::CheckOnly )
        {
            if ( validateGenerated( assetPaths, graphID, paths, result ) == false && pOutChangedCount != nullptr )
                ++*pOutChangedCount;
            return true; // 낡음은 부르는 쪽이 센 값으로 정한다
        }
        return writeGenerated( assetPaths, graphID, paths, result, pOutChangedCount );
    }

    MaterialGraphSourceList MaterialGraphCooker::collectSources( const AbsolutePath& contentRoot )
    {
        MaterialGraphSourceList sources{};
        vector<CookSourceFile>  listSource;
        sources._bComplete = CookSourceRules::collectFilesToCook( contentRoot, { MaterialGraphDef::kExtension, MaterialGraphNodeLibraryDef::kExtension }, listSource );
        for ( const CookSourceFile& source : listSource )
        {
            const bool      bLibrary = StringUtil::endsWith( source.getAssetID(), MaterialGraphNodeLibraryDef::kExtension, TextCase::IgnoreCase );
            vector<string>& listID   = bLibrary ? sources._listLibraryID : sources._listGraphID;
            listID.push_back( source.getAssetID() );
        }
        return sources;
    }

    bool MaterialGraphCooker::cookSources( const AssetPaths& assetPaths, const MaterialGraphSourceList& sources, WriteMode mode, uint32* pOutChangedCount )
    {
        // 팩의 노드 종류는 그래프보다 먼저 읽는다. 틀린 선언은 오류로 남고, 그 종류를 쓰는 그래프는 모르는 종류로 진다.
        MaterialGraphNodeLibrary      packTypes;
        bool                          bAllRefreshed = packTypes.loadFiles( sources._listLibraryID ) && sources._bComplete;
        unordered_map<string, string> mapStemOwner;
        for ( const string& graphID : sources._listGraphID )
        {
            bAllRefreshed = cookGraph( assetPaths, packTypes, graphID, mode, mapStemOwner, pOutChangedCount ) && bAllRefreshed;
        }
        return bAllRefreshed;
    }

    bool MaterialGraphCooker::cookAll( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, WriteMode mode, uint32* pOutChangedCount )
    {
        return cookSources( assetPaths, collectSources( contentRoot ), mode, pOutChangedCount );
    }
} // namespace sw
