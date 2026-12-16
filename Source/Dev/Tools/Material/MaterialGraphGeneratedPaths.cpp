#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphGeneratedPaths.h"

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

#include "Dev/Engine/Graphics/Shader/Compile/IShaderSourceGenerator.h"
#include "Dev/Tools/DevToolsAssetWriteAccess.h"
#include "Dev/Tools/Material/MaterialGraphCompileResult.h"
#include "Dev/Tools/Material/MaterialGraphDef.h"
#include "Dev/Tools/Material/MaterialGraphNodeLibrary.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetGUID.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

namespace sw
{
    namespace
    {
        struct MaterialGraphCookInternal
        {
            static constexpr string_view kMaterialsSegment      = "/materials/";
            static constexpr string_view kShaderSuffix          = ".hlsl";
            static constexpr uint32      kHashDigitCount        = 8;
            static constexpr uint32      kPreviewHashDigitCount = 16; ///< 미리보기 줄기에 붙이는 그래프 경로 해시(FNV1a64) 자릿수

            /**
             * @brief 디스크의 글이 @p text 와 다르면 씁니다. 생성 머티리얼의 GUID 머리는 있던 것을 옮기고 처음이면 새로 받는다(`AssetIdentityRules::writeHeaderText`).
             *        셰이더(.hlsl)는 머리 자리가 아니라 글 그대로 쓰고, 정체성은 `ensureShaderIdentity` 가 곁의 `.meta` 로 준다.
             */
            [[nodiscard]] static bool writeIfChanged( const optional<AbsolutePath>& diskPath, string_view assetID, string_view text, uint32* pOutWrittenCount )
            {
                if ( diskPath.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "MaterialGraph.GeneratedPathUnresolved", "Generated material graph file '%#' has no disk path", assetID );
                    return false;
                }
                bool bWritten = false;
                if ( AssetIdentityRules::getProjectRules().writeHeaderText( *diskPath, assetID, text, &bWritten ) == false )
                    return false; // 까닭은 쓰기가 남겼다
                if ( bWritten && pOutWrittenCount != nullptr )
                    ++*pOutWrittenCount;
                return true;
            }

            /** @brief 디스크의 글이 `writeIfChanged` 가 쓸 글과 같으면 true 입니다(줄 끝을 무시하고 있던 GUID 머리를 옮겨 견준다 — `writeHeaderText` 의 비교). 없거나 읽지 못하면 다르다. */
            [[nodiscard]] static bool isCurrent( const optional<AbsolutePath>& diskPath, string_view text )
            {
                string existing;
                if ( diskPath.has_value() == false || FileUtil::readOptionalTextFile( *diskPath, existing ) != ReadResult::Read )
                    return false;
                const string existingLF = StringUtil::replace( existing, "\r", "" );
                return AssetGUIDHeader::isSameAfterCarryOver( existingLF, text );
            }

            /** @brief 파일 이름이 같은 줄기의 해시 셰이더(`<줄기>_<16 진 8 자>.hlsl`)이면 true 입니다 — 줄기가 `a` 일 때 `a_b.hlsl` 을 지우지 않게 모양까지 본다. */
            [[nodiscard]] static bool isHashedShaderOfStem( string_view fileName, string_view stem )
            {
                const size_t expected = stem.size() + 1 + kHashDigitCount + kShaderSuffix.size();
                if ( fileName.size() != expected || StringUtil::startsWith( fileName, stem ) == false || fileName[stem.size()] != '_' || StringUtil::endsWith( fileName, kShaderSuffix ) == false )
                    return false;
                for ( const utf8 c : fileName.substr( stem.size() + 1, kHashDigitCount ) )
                {
                    const bool bHexDigit = ( '0' <= c && c <= '9' ) || ( 'a' <= c && c <= 'f' );
                    if ( bHexDigit == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 옛 셰이더 곁의 서술(`.meta`)을 지금 셰이더로 옮깁니다 — 생성 셰이더의 정체성(GUID)은 해시 이름이 바뀌어도 그 그래프의 셰이더 하나로 남는다
             *        (생성 머티리얼이 머리를 옮겨 쓰는 것과 같은 규칙). 지금 셰이더에 서술이 이미 있으면 옛 것만 지운다.
             */
            static void carryStaleMeta( const AbsolutePath& staleShaderPath, const AbsolutePath& currentShaderPath )
            {
                const AbsolutePath staleMetaPath = AssetMeta::makePath( staleShaderPath );
                if ( FileUtil::exists( staleMetaPath ) == false )
                    return;
                const AbsolutePath currentMetaPath = AssetMeta::makePath( currentShaderPath );
                if ( FileUtil::exists( currentMetaPath ) == false )
                {
                    string                    metaText;
                    AssetMeta                 meta;
                    const optional<AssetGUID> guid = FileUtil::readTextFile( staleMetaPath, metaText ).has_value() ? meta.parseXML( metaText, staleMetaPath.str() ) : nullopt;
                    if ( guid.has_value() == false || AssetMeta::saveBeside( currentShaderPath, *guid, meta._listImportOverride ) == false )
                    {
                        SW_LOG_WARNING_ID( "MaterialGraph.ShaderMetaNotCarried", "Could not carry '%#' to the new generated shader '%#' - it keeps a new identity", staleMetaPath.str(), currentShaderPath.str() );
                        return; // 옛 서술을 남겨 손으로 옮길 수 있게 한다
                    }
                }
                if ( FileUtil::removeFile( staleMetaPath ).has_value() == false )
                    SW_LOG_WARNING_ID( "MaterialGraph.StaleShaderNotRemoved", "Could not remove old generated shader '%#'", staleMetaPath.str() );
            }

            /** @brief 같은 줄기의 옛 해시 셰이더(@p currentShaderPath 말고)를 모읍니다. */
            static void collectStaleShaders( const optional<AbsolutePath>& folder, const MaterialGraphGeneratedPaths& paths, string_view currentShaderPath, vector<AbsolutePath>& outListFile )
            {
                outListFile.clear();
                if ( folder.has_value() == false || FileUtil::isFolder( *folder ) == false )
                    return;
                vector<AbsolutePath> listFile;
                if ( FileUtil::collectFiles( *folder, kShaderSuffix, listFile, ScanDepth::TopOnly ) == false )
                    return;
                const string currentName{ PathText::getFileNamePart( currentShaderPath ) };
                for ( AbsolutePath& filePath : listFile )
                {
                    const string fileName{ PathText::getFileNamePart( filePath.str() ) };
                    if ( fileName != currentName && isHashedShaderOfStem( fileName, paths._stem ) )
                        outListFile.push_back( std::move( filePath ) );
                }
            }

            /**
             * @brief 지금 셰이더 @p shaderPath 의 정체성을 세웁니다 — 생성 머티리얼이 그것을 GUID 로 가리키므로 머티리얼 글보다 먼저다. 옛 셰이더의 서술을 옮기고(`carryStaleMeta`), 옮길 것이 없으면 새로 준다.
             * @details 미리보기(작업 도메인)의 셰이더는 정체성을 갖지 않는다 — 머티리얼은 경로로 가리킨다.
             */
            [[nodiscard]] static bool ensureShaderIdentity( const optional<AbsolutePath>& shadersFolder, const optional<AbsolutePath>& diskPath, const MaterialGraphGeneratedPaths& paths,
                                                            string_view shaderPath )
            {
                if ( AssetPaths::isScratchAssetID( shaderPath ) || AssetIndex::resolveGUID( shaderPath ).has_value() || diskPath.has_value() == false )
                    return true; // 디스크 자리가 없으면 쓰기가 이미 오류를 남겼다
                vector<AbsolutePath> listStale;
                collectStaleShaders( shadersFolder, paths, shaderPath, listStale );
                for ( const AbsolutePath& stalePath : listStale )
                {
                    carryStaleMeta( stalePath, *diskPath );
                }
                string             metaText;
                AssetMeta          meta;
                const AbsolutePath metaPath = AssetMeta::makePath( *diskPath );
                if ( FileUtil::exists( metaPath ) )
                {
                    const optional<AssetGUID> guid = FileUtil::readTextFile( metaPath, metaText ).has_value() ? meta.parseXML( metaText, metaPath.str() ) : nullopt;
                    if ( guid.has_value() == false )
                        return false; // 서술이 까닭을 남겼다
                    AssetIndex::record( *guid, shaderPath );
                    return true;
                }
                AssetIdentityRules rules;
                return rules.load( ProcessRoots::get()._project ) && rules.assignNewIdentity( *diskPath, shaderPath );
            }

            /** @brief 같은 줄기의 옛 해시 셰이더를 지웁니다. 남겨 두면 그 내용을 아무도 안 쓰는데 쿠킹 입력과 저장소에 쌓인다. 곁의 서술은 지금 셰이더로 옮긴다(`carryStaleMeta`). */
            static void removeStaleShaders( const optional<AbsolutePath>& shadersFolder, const MaterialGraphGeneratedPaths& paths, string_view currentShaderPath )
            {
                vector<AbsolutePath> listStale;
                collectStaleShaders( shadersFolder, paths, currentShaderPath, listStale );
                const string currentName{ PathText::getFileNamePart( currentShaderPath ) };
                for ( const AbsolutePath& filePath : listStale )
                {
                    carryStaleMeta( filePath, filePath.getParent().join( currentName ) );
                    if ( FileUtil::removeFile( filePath ).has_value() == false )
                        SW_LOG_WARNING_ID( "MaterialGraph.StaleShaderNotRemoved", "Could not remove old generated shader '%#'", filePath.str() );
                }
            }
        };

        /** @brief 머티리얼 그래프 컴파일러를 쿠킹 전 셰이더 소스 생성기로 겁니다 — 셰이더 쿠커(`ShaderBatchCooker`)는 이 창구만 부르고 컴파일러를 모른다. */
        class MaterialGraphSourceGenerator final : public IShaderSourceGenerator
        {
        public:
            const utf8* getName() const override { return "MaterialGraph"; }
            bool        refreshAll( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, uint32& outWrittenCount ) const override
            {
                return MaterialGraphGeneratedPaths::refreshAll( assetPaths, contentRoot, WriteMode::Apply, &outWrittenCount );
            }
        };

        const MaterialGraphSourceGenerator   s_materialGraphSourceGenerator;
        const ShaderSourceGeneratorRegistrar s_materialGraphSourceGeneratorRegistrar{ &s_materialGraphSourceGenerator };

        /**
         * @brief 생성물을 셰이더 쿠킹 없이 다시 쓰거나(`--refresh-material-graphs`) 낡았는지만 보는(`--check-material-graphs`) 헤드리스 작업입니다.
         * @details 쿠킹(`--cook-shaders`)도 시작할 때 다시 쓰지만 `-cooked-dir` 와 전체 컴파일이 따라온다. 그래프를 고친 뒤 생성물만 맞추는 길이다(언리얼 커맨드릿의 `-run=` 과 같은 자리).
         */
        struct MaterialGraphCommandletInternal
        {
            static bool isRequested( const CommandLine& commandLine )
            {
                return commandLine.isFlagGiven( CommandLineArgument::REFRESH_MATERIAL_GRAPHS ) || commandLine.isFlagGiven( CommandLineArgument::CHECK_MATERIAL_GRAPHS );
            }

            static bool run( CommandletContext& context )
            {
                const WriteMode   mode         = context._commandLine.isFlagGiven( CommandLineArgument::CHECK_MATERIAL_GRAPHS ) ? WriteMode::CheckOnly : WriteMode::Apply;
                const AssetPaths& assetPaths   = engine::getSubsystem<AssetPaths>();
                uint32            changedCount = 0;
                const bool        bCompiled    = MaterialGraphGeneratedPaths::refreshAll( assetPaths, assetPaths.getRootFolderPath(), mode, &changedCount );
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

    SW_COMMANDLET( materialGraphs, "MaterialGraphs", CommandletPriority::kMaterialGraphs, Client, Direct, Source, &MaterialGraphCommandletInternal::isRequested, &MaterialGraphCommandletInternal::run );

    bool MaterialGraphGeneratedPaths::makeGeneratedPaths( string_view graphID, MaterialGraphGeneratedPaths& outPaths )
    {
        using Internal          = MaterialGraphCookInternal;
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
        outPaths._shadersFolder.append( "/shaders/matgraph" );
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

    bool MaterialGraphGeneratedPaths::claimStem( unordered_map<string, string>& inoutMapStemOwner, const MaterialGraphGeneratedPaths& paths, string_view graphID )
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

    MaterialGraphGeneratedPaths MaterialGraphGeneratedPaths::makePreviewPaths( const MaterialGraphGeneratedPaths& paths )
    {
        // 미리보기는 모든 도메인의 그래프가 scratch 폴더 하나를 같이 쓴다. 줄기만 쓰면 `game/a/materials/x` 와 `game/b/materials/x`(또는 `a/b` 와 `a_b`)가
        // 같은 줄기를 받아 한쪽 미리보기가 다른 쪽 셰이더를 옛 것으로 지운다(`removeStaleShaders`). 그래프 경로의 해시를 붙여 그래프마다 줄기를 따로 둔다.
        StringBuilder<constant::buffer::kMax32> graphHash;
        graphHash.appendFormat( "%#", Fmt( Hash::compute( paths._materialPath, TextCase::Exact ),
                                           Format( MaterialGraphCookInternal::kPreviewHashDigitCount, Format::Padding::Zero ).hex() ) );
        MaterialGraphGeneratedPaths preview;
        preview._shadersFolder = string{ AssetPaths::getDomainName( AssetDomainRole::Scratch ) };
        preview._shadersFolder.append( "/shaders/matgraph" );
        preview._stem = paths._stem;
        preview._stem.append( "_" ).append( graphHash.view() );
        preview._materialPath = string{ AssetPaths::getDomainName( AssetDomainRole::Scratch ) };
        preview._materialPath.append( "/materials/matgraph/" ).append( preview._stem ).append( ".preview.material" );
        return preview;
    }

    string MaterialGraphGeneratedPaths::makeShaderPath( const MaterialGraphGeneratedPaths& paths, const MaterialGraphCompileResult& result )
    {
        StringBuilder<constant::buffer::kMax16> hash;
        hash.appendFormat( "%#", Fmt( result._contentHash, Format( MaterialGraphCookInternal::kHashDigitCount, Format::Padding::Zero ).hex() ) );
        string path = paths._shadersFolder;
        path.append( "/" ).append( paths._stem ).append( "_" ).append( hash.view() ).append( MaterialGraphCookInternal::kShaderSuffix );
        return path;
    }

    optional<AbsolutePath> MaterialGraphGeneratedPaths::openForWrite( const AssetPaths& assetPaths, string_view assetID )
    {
        const optional<DiskPath> diskPath = assetPaths.toDiskPath( assetID );
        return diskPath.has_value() ? optional<AbsolutePath>{ DevToolsAssetWriteAccess::toWritablePath( *diskPath ) } : nullopt;
    }

    bool MaterialGraphGeneratedPaths::writeGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphGeneratedPaths& paths, const MaterialGraphCompileResult& result, uint32* pOutWrittenCount )
    {
        using Internal          = MaterialGraphCookInternal;
        const string shaderPath = makeShaderPath( paths, result );
        // 셰이더를 먼저 쓴다 — 머티리얼이 가리키는 파일이 늘 있어야 감시가 먼저 머티리얼을 다시 읽어도 컴파일이 된다.
        const optional<AbsolutePath> shaderDiskPath = openForWrite( assetPaths, shaderPath );
        const optional<AbsolutePath> shadersFolder  = openForWrite( assetPaths, paths._shadersFolder );
        if ( Internal::writeIfChanged( shaderDiskPath, shaderPath, result._hlsl, pOutWrittenCount ) == false )
            return false;
        if ( Internal::ensureShaderIdentity( shadersFolder, shaderDiskPath, paths, shaderPath ) == false )
            return false;
        const string materialText = MaterialGraphCompileResult::makeMaterialText( result, paths._stem, shaderPath, graphID );
        if ( Internal::writeIfChanged( openForWrite( assetPaths, paths._materialPath ), paths._materialPath, materialText, pOutWrittenCount ) == false )
            return false;
        Internal::removeStaleShaders( shadersFolder, paths, shaderPath );
        return true;
    }

    bool MaterialGraphGeneratedPaths::validateGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphGeneratedPaths& paths, const MaterialGraphCompileResult& result )
    {
        using Internal                    = MaterialGraphCookInternal;
        const string         shaderPath   = makeShaderPath( paths, result );
        const string         materialText = MaterialGraphCompileResult::makeMaterialText( result, paths._stem, shaderPath, graphID );
        vector<AbsolutePath> listStale;
        Internal::collectStaleShaders( openForWrite( assetPaths, paths._shadersFolder ), paths, shaderPath, listStale );
        // shortcut: 정체성(셰이더 곁 .meta, 머리 없는 .gen.material 에 쓰기 모드가 붙일 GUID)은 보지 않는다, 그 누락이 실제로 커밋되면 `ensureShaderIdentity` 의 판정을 여기서도 부른다.
        const bool bCurrent = listStale.empty() && Internal::isCurrent( openForWrite( assetPaths, shaderPath ), result._hlsl ) &&
                              Internal::isCurrent( openForWrite( assetPaths, paths._materialPath ), materialText );
        if ( bCurrent == false )
            SW_LOG_ERROR_ID( "MaterialGraph.GeneratedStale", "%#: generated files do not match the graph - run App --refresh-material-graphs -unattended and commit them", graphID );
        return bCurrent;
    }

    bool MaterialGraphGeneratedPaths::refreshGraph( const AssetPaths& assetPaths, string_view graphID, WriteMode mode, unordered_map<string, string>& inoutMapStemOwner, uint32* pOutChangedCount )
    {
        MaterialGraphDef graph;
        if ( graph.loadFromAsset( AssetID{ graphID } ) == false )
            return false;
        if ( MaterialGraphCompileResult::isSubgraph( graph ) )
            return true; // 쓰는 그래프를 컴파일할 때 함께 검사된다
        MaterialGraphGeneratedPaths paths;
        if ( makeGeneratedPaths( graphID, paths ) == false || claimStem( inoutMapStemOwner, paths, graphID ) == false )
            return false;
        MaterialGraphCompileResult result;
        if ( MaterialGraphCompileResult::compile( graph, graphID, result ) == false )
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

    bool MaterialGraphGeneratedPaths::refreshAll( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, WriteMode mode, uint32* pOutChangedCount )
    {
        // 팩의 노드 종류는 그래프보다 먼저 읽어 이 갱신 동안 올려 둔다. 틀린 선언은 오류로 남고, 그 종류를 쓰는 그래프는 모르는 종류로 진다.
        MaterialGraphNodeLibrary      packKinds;
        bool                          bAllRefreshed = packKinds.loadAll( contentRoot );
        vector<AbsolutePath>          listFile;
        unordered_map<string, string> mapStemOwner;
        if ( FileUtil::isFolder( contentRoot ) && AssetPaths::collectContentFiles( contentRoot, MaterialGraphDef::kExtension, listFile ) == false )
            return false;
        for ( const AbsolutePath& filePath : listFile )
        {
            string relativePath;
            if ( FileUtil::makeRelativePath( contentRoot, filePath, relativePath ) == false )
            {
                SW_LOG_ERROR_ID( "MaterialGraph.PathOutsideContent", "Material graph '%#' is not under the content root '%#'", filePath.str(), contentRoot.str() );
                bAllRefreshed = false;
                continue;
            }
            bAllRefreshed = refreshGraph( assetPaths, PathText::normalizeSeparators( relativePath ), mode, mapStemOwner, pOutChangedCount ) && bAllRefreshed;
        }
        return bAllRefreshed;
    }
} // namespace sw
