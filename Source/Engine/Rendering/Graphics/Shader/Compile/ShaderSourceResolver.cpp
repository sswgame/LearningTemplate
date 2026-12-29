#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/System/Config/RHIBackend.h"

namespace sw
{
    namespace
    {
        struct ShaderSourceResolverInternal
        {
            /** @brief 문제 한 줄을 서식으로 만들어 더합니다. */
            template <typename... Args>
            static void appendProblem( vector<string>& outProblems, const utf8* pFormat, const Args&... args )
            {
                StringBuilder<constant::buffer::kMax512> sb;
                sb.appendFormat( pFormat, args... );
                outProblems.emplace_back( sb.c_str(), sb.size() );
            }

            /** @brief 소스 절대 경로를 @p shadersDir 기준 소문자 상대 경로로 바꿉니다. 그 아래가 아니면 빈 글입니다. */
            static string makeRelativeKey( string_view absSourcePath, const string& shadersDir )
            {
                const string norm = PathUtil::normalizeSeparators( absSourcePath );
                if ( norm.size() <= shadersDir.size() + 1 )
                    return string{};
                return StringUtil::toLower( norm.substr( shadersDir.size() + 1 ).c_str() );
            }

            /** @brief 도메인 발견의 기준인 우선순위 설정이 쓸 수 있으면 true 입니다. 비었거나 도메인 종류(engine · common)가 빠졌으면 오류를 남깁니다. */
            [[nodiscard]] static bool validatePriority( const vector<string>& priorities )
            {
                if ( priorities.empty() )
                {
                    SW_LOG_ERROR_ID( "ShaderSource.ShaderDomainsCannotFound", "Shader domains cannot be found: _assetSearchPriorities (EngineConfig.json) is empty" );
                    return false;
                }
                for ( const utf8* pType : constant::path::kSharedPacks )
                {
                    if ( VectorUtil::contains( priorities, string( pType ) ) == false )
                    {
                        SW_LOG_ERROR_ID( "ShaderSource.ShaderDomainsCannotFound2", "Shader domains cannot be found: _assetSearchPriorities (EngineConfig.json) has no '%#' (the shader include root type)", pType );
                        return false;
                    }
                }
                return true;
            }

            /** @brief @p shadersDir(`<도메인>/shaders`)의 `.hlsli` 가 include 루트 도메인의 `.hlsli` 와 같은 상대 경로이면 그 쌍을 적습니다. 문제가 없으면 true 입니다. */
            [[nodiscard]] static bool validateNoShadowedHeadersInFolder( const vector<ShaderIncludeRootDomain>& rootDomains, const DiskPath& shadersDir, vector<string>& outProblems )
            {
                vector<DiskPath> ownList;
                if ( FileUtil::isFolder( shadersDir ) && FileUtil::collectFiles( shadersDir, ".hlsli", ownList, ScanDepth::Recursive ) == false )
                {
                    appendProblem( outProblems, "%#: the headers could not all be listed - shadowing is not known", shadersDir.str() );
                    return false;
                }
                // 모으는 것은 `.hlsli` 뿐이라 쿠킹 바이너리(`shaders/bin`)는 섞이지 않는다. 절대 경로 글로 거르면 저장소 경로의 `bin` 폴더가 헤더를 통째로 뺀다.
                unordered_set<string> ownKeySet;
                for ( const DiskPath& ownPath : ownList )
                {
                    ownKeySet.insert( makeRelativeKey( ownPath.str(), shadersDir.str() ) );
                }

                const string ownDirLower = StringUtil::toLower( shadersDir.c_str() );
                bool         bClean      = true;
                for ( const ShaderIncludeRootDomain& rootDomain : rootDomains )
                {
                    const DiskPath rootDir = rootDomain._shadersFolder;
                    if ( StringUtil::toLower( rootDir.c_str() ) == ownDirLower )
                        continue;
                    vector<DiskPath> rootHeaders;
                    if ( FileUtil::collectFiles( rootDir, ".hlsli", rootHeaders, ScanDepth::Recursive ) == false )
                    {
                        appendProblem( outProblems, "%#: the headers could not all be listed - shadowing is not known", rootDir.str() );
                        bClean = false;
                        continue;
                    }
                    for ( const DiskPath& headerPath : rootHeaders )
                    {
                        const string key = makeRelativeKey( headerPath.str(), rootDir.str() );
                        if ( key.empty() == false && ContainerUtil::contains( ownKeySet, key ) )
                        {
                            appendProblem( outProblems, "%#: header '%#' has the same name as '%#/shaders/%#' and would hide it (rename it)", shadersDir.str(), key, rootDomain._domain, key );
                            bClean = false;
                        }
                    }
                }
                return bClean;
            }

            /** @brief 후보 하나를 디스크에서 읽어 작업 입력 값과 함께 줍니다(표 없이). 입력 값을 지으므로 쿠킹 작업 안에서만 부른다. */
            static ShaderIncludeCache::File readFromDisk( const DiskPath& candidate )
            {
                ShaderIncludeCache::File file;
                if ( FileUtil::isRegularFile( candidate ) == false )
                {
                    file._input = CookJob::makeDiskInput( candidate, nullopt );
                }
                else if ( FileUtil::readFile( candidate, file._bytes ).has_value() ) // 실패 로그는 readFile 이 남긴다
                {
                    file._input     = CookJob::makeDiskInput( candidate, ContentHash::computeBytesHash( file._bytes ) );
                    file._bReadable = file._input.has_value() ? SW_TRUE : SW_FALSE;
                }
                return file;
            }
        };
    } // namespace

    optional<string_view> ShaderSourceID::getShadersFolder() const
    {
        // 칸 단위로 본다 — `myshaders/` 나 `shadersx/` 는 `shaders` 칸이 아니다(예전 글자 검색 `shaders/` 는 앞을, `/shaders/` 는 둘 다 놓쳤다).
        const string_view id     = _id.view();
        size_t            begin  = id.find( '/' ); // 첫 칸은 도메인이다 - `shaders` 가 맨 앞이면 도메인이 없는 id 라 받지 않는다
        const string_view folder = constant::path::kShaderFolder;
        while ( begin != string_view::npos )
        {
            const size_t      componentBegin = begin + 1;
            const size_t      componentEnd   = id.find( '/', componentBegin );
            const string_view component      = id.substr( componentBegin, componentEnd == string_view::npos ? string_view::npos : componentEnd - componentBegin );
            if ( componentEnd == string_view::npos )
                return nullopt; // 마지막 칸은 파일 이름이다
            if ( StringUtil::equals( component, folder, TextCase::IgnoreCase ) )
                return id.substr( 0, componentEnd );
            begin = componentEnd;
        }
        return nullopt;
    }

    optional<string_view> ShaderSourceID::getDomain() const
    {
        const optional<string_view> shadersFolder = getShadersFolder();
        if ( shadersFolder.has_value() == false )
            return nullopt;
        // 끝 칸은 `shaders` 와 길이가 같다(대소문자만 다를 수 있다) - 그 칸과 앞 `/` 를 뗀다.
        return shadersFolder->substr( 0, shadersFolder->size() - string_view( constant::path::kShaderFolder ).size() - 1 );
    }

    string ShaderSourceID::getStemLower() const
    {
        return StringUtil::toLower( PathUtil::removeExtension( PathUtil::getFileNamePart( _id.view() ) ) );
    }

    optional<ShaderBinaryLocation> ShaderBinaryLocation::make( const ShaderSourceID& source, RHIBackend format )
    {
        const optional<string_view> shadersFolder = source.getShadersFolder();
        if ( shadersFolder.has_value() == false )
            return nullopt;
        return makeUnderShadersFolder( *shadersFolder, format );
    }

    ShaderBinaryLocation ShaderBinaryLocation::makeForDomain( string_view domain, RHIBackend format )
    {
        return makeUnderShadersFolder( PathUtil::joinPath( domain, constant::path::kShaderFolder ), format );
    }

    ShaderBinaryLocation ShaderBinaryLocation::makeUnderShadersFolder( string_view shadersFolder, RHIBackend format )
    {
        ShaderBinaryLocation location;
        location._binFolder = PathUtil::joinPath( PathUtil::joinPath( shadersFolder, kBinFolder ), ShaderCooker::getSubfolderForFormat( format ) );
        return location;
    }

    optional<RHIBackend> ShaderBinaryLocation::findBinaryFormat( string_view path )
    {
        const vector<string_view> parts = StringUtil::split( path, "/", StringUtil::kSplitDropEmpty );
        for ( size_t index = 0; index + 3 < parts.size(); ++index ) // `shaders` · `bin` · 형식 폴더 · 파일
        {
            if ( StringUtil::equals( parts[index], constant::path::kShaderFolder, TextCase::IgnoreCase ) == false )
                continue;
            if ( StringUtil::equals( parts[index + 1], kBinFolder, TextCase::IgnoreCase ) == false )
                return nullopt;
            return ShaderCooker::findFormatForSubfolder( parts[index + 2] );
        }
        return nullopt;
    }

    AssetID ShaderBinaryLocation::makeFileID( string_view fileName ) const
    {
        return AssetID{ PathUtil::joinPath( _binFolder, fileName ) };
    }

    ShaderIncludeCache::ShaderIncludeCache()
        : _mutex{}
        , _fileMap{}
    {
    }

    shared_ptr<const ShaderIncludeCache::File> ShaderIncludeCache::read( const DiskPath& candidate )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _fileMap.find( candidate.str() );
            if ( iter != _fileMap.end() )
                return iter->second;
        }
        // 디스크는 잠금 밖에서 읽는다 — 두 워커가 함께 읽어도 먼저 넣은 것을 둘 다 쓴다.
        sw::shared_ptr<File> pFile = sw::make_shared<File>( ShaderSourceResolverInternal::readFromDisk( candidate ) );
        ScopedLock<mutex>    lock{ _mutex };
        return _fileMap.emplace( candidate.str(), std::move( pFile ) ).first->second;
    }

    ShaderIncludeResolver::ShaderIncludeResolver( vector<ShaderIncludeRootDomain> rootDomains, shared_ptr<ShaderIncludeCache> pCache )
        : _rootDomains{ std::move( rootDomains ) }
        , _pCache{ std::move( pCache ) }
    {
    }

    optional<DiskPath> ShaderIncludeResolver::findInclude( const ShaderCompileInput& input, string_view includeName, vector<uint8>& outBytes ) const
    {
        for ( const DiskPath& root : input._includeRoots )
        {
            const optional<AbsolutePath> candidate = AbsolutePath::isStrictAbsolute( includeName ) ? nullopt : AbsolutePath::tryResolve( includeName, root );
            if ( candidate.has_value() == false )
                continue;
            const optional<DiskPath> found = readInclude( *candidate, outBytes );
            if ( found.has_value() )
                return found;
        }
        return nullopt;
    }

    optional<DiskPath> ShaderIncludeResolver::readInclude( const DiskPath& candidate, vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        if ( CookJob::isInsideJob() == false )
        {
            // 작업 밖(엔진 범위 없는 도구 · 테스트)은 입력 값을 짓지 않는다. 쿠킹 세션 안이면 `recordDiskReadInput` 이 읽기를 거절한다.
            if ( FileUtil::isRegularFile( candidate ) == false || FileUtil::readFile( candidate, outBytes ).has_value() == false )
                return nullopt;
            return CookJob::recordDiskReadInput( candidate, outBytes.data(), outBytes.size() ) ? optional<DiskPath>{ candidate } : nullopt;
        }
        const shared_ptr<const ShaderIncludeCache::File> pFile = _pCache != nullptr ? _pCache->read( candidate )
                                                                                    : shared_ptr<const ShaderIncludeCache::File>( sw::make_shared<ShaderIncludeCache::File>( ShaderSourceResolverInternal::readFromDisk( candidate ) ) );
        if ( pFile->_input.has_value() )
            CookJob::replayInputs( span<const CookInput>( &*pFile->_input, 1 ) );
        if ( pFile->_bReadable == SW_FALSE )
            return nullopt;
        outBytes = pFile->_bytes;
        return candidate;
    }

    bool ShaderIncludeResolver::validateNoShadowedHeaders( const DiskPath& shadersFolder, vector<string>& outProblems ) const
    {
        return ShaderSourceResolverInternal::validateNoShadowedHeadersInFolder( _rootDomains, shadersFolder, outProblems );
    }

    ShaderSourceResolver::ShaderSourceResolver( const AssetPaths& assetPaths, ShaderIncludeResolver includeResolver )
        : _pAssetPaths{ &assetPaths }
        , _includeResolver{ std::move( includeResolver ) }
    {
    }

    optional<ShaderSourceResolver> ShaderSourceResolver::make( const AssetPaths& assetPaths, shared_ptr<ShaderIncludeCache> pCache )
    {
        if ( ShaderSourceResolverInternal::validatePriority( assetPaths.getSearchPriority() ) == false )
            return nullopt; // 오류는 위 함수가 남겼다
        // 셰이더 `#include` 가 자기 폴더 다음으로 찾는 도메인 종류(`engine`, `common` 순)의 `<도메인>/shaders` 다.
        vector<ShaderIncludeRootDomain> rootDomains;
        for ( const utf8* pDomain : constant::path::kSharedPacks )
        {
            const string             domain{ pDomain };
            const optional<DiskPath> folder = assetPaths.toDiskPath( PathUtil::joinPath( domain, constant::path::kShaderFolder ) );
            const bool               bFound = folder.has_value() && FileUtil::isFolder( *folder );
            // 엔진 헤더는 필수다. 공용 팩의 `shaders` 는 셰이더를 가진 때만 있다(git 은 빈 폴더를 두지 않는다) — 없으면 `#include` 뿌리가 아니다.
            if ( bFound == false && domain != constant::path::kEnginePack )
                continue;
            if ( bFound == false )
            {
                SW_LOG_ERROR_ID( "ShaderSource.ShaderIncludeRootNo", "Shader include root '%#/%#' has no folder on disk - the engine headers cannot be found", domain, constant::path::kShaderFolder );
                return nullopt;
            }
            rootDomains.push_back( ShaderIncludeRootDomain{ domain, *folder } );
        }
        return ShaderSourceResolver{
            assetPaths, ShaderIncludeResolver{ std::move( rootDomains ), std::move( pCache ) }
        };
    }

    expected<ShaderCompileInput> ShaderSourceResolver::resolve( const ShaderSourceID& source ) const
    {
        const optional<string_view> shadersFolderID = source.getShadersFolder();
        if ( shadersFolderID.has_value() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "Shader source id has no domain 'shaders' folder", source.str() } );
        const optional<DiskPath> sourceFile = _pAssetPaths->findLooseFile( source.str() );
        if ( sourceFile.has_value() == false || FileUtil::isRegularFile( *sourceFile ) == false )
            return unexpected( Error{ ErrorType::NotFound, "Shader source file not found", source.str() } );
        const optional<DiskPath> shadersFolder = _pAssetPaths->toDiskPath( *shadersFolderID );
        const bool               bInsideFolder = shadersFolder.has_value() &&
                                                 PathUtil::isPathUnderRoot( shadersFolder->str(), sourceFile->str(), RootInclusion::IncludeRoot );
        if ( bInsideFolder == false )
        {
            // 스탬프 키와 가림 검사는 소스가 자기 `shaders` 폴더 아래라는 데 기댄다 - 다른 자리로 풀린 소스(덮어쓴 도메인)를 고르지 않고 멈춘다.
            return unexpected( Error{ ErrorType::InvalidArgument, "Shader source resolves outside its 'shaders' folder", sourceFile->str() } );
        }

        const optional<AbsolutePath> sourceDir = AbsolutePath::tryMake( PathUtil::getFolderPart( sourceFile->str() ) );
        if ( sourceDir.has_value() == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "Shader source folder cannot be resolved", sourceFile->str() } );
        vector<DiskPath> includeRoots{ *sourceDir };
        for ( const ShaderIncludeRootDomain& rootDomain : _includeResolver.getRootDomains() )
        {
            includeRoots.push_back( rootDomain._shadersFolder );
        }
        return ShaderCompileInput{ *sourceFile, *shadersFolder, std::move( includeRoots ) };
    }

    optional<DiskPath> ShaderSourceResolver::findDomainShadersFolder( string_view domain ) const
    {
        const optional<DiskPath> folder = _pAssetPaths->toDiskPath( PathUtil::joinPath( domain, constant::path::kShaderFolder ) );
        return folder.has_value() && FileUtil::isFolder( *folder ) ? folder : nullopt;
    }
} // namespace sw
