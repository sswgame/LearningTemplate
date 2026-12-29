#include "pch.h"

#include "Core/File/PathUtil.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 에셋 id 비교 규칙의 글자 하나입니다(`normalizePath` 와 같다: `\` → `/`, 모든 OS 에서 소문자). */
        utf8 foldAssetIDChar( utf8 ch )
        {
            return ch == '\\' ? '/' : CharUtil::toLower( ch );
        }
    } // namespace

    void PathUtil::splitPath( string_view fullPath, string_view& outFolderPath, string_view& outFileName )
    {
        const size_t nameStart = PathRules::findFileNameStart( fullPath );
        outFolderPath          = fullPath.substr( 0, nameStart );
        outFileName            = fullPath.substr( nameStart );
    }

    string_view PathUtil::getFileNamePart( string_view fullPath )
    {
        return fullPath.substr( PathRules::findFileNameStart( fullPath ) );
    }

    string_view PathUtil::getFolderPart( string_view fullPath )
    {
        // 루트의 부모는 없다 — 위로 오르는 걸음(`FileWriteTarget::open` …)이 빈 글에서 멈춘다. 부모가 루트면 루트 구분자를 남긴다(`DiskPath::getParent` 와 한 규칙).
        const size_t parentLength = PathRules::findParentLength( fullPath );
        return parentLength == string_view::npos ? string_view{} : fullPath.substr( 0, parentLength );
    }

    string_view PathUtil::getExtension( string_view fileName )
    {
        const size_t dot = PathRules::findExtensionDot( fileName );
        return dot == string_view::npos ? string_view{} : fileName.substr( dot );
    }

    bool PathUtil::hasExtension( string_view fileName, string_view extension )
    {
        if ( extension.empty() || fileName.empty() )
            return false;

        string_view expected = extension;
        if ( expected.front() == '.' )
            expected.remove_prefix( 1 );

        const size_t start = PathRules::findFileNameStart( fileName );
        const size_t dot   = PathRules::findExtensionDot( fileName );
        if ( dot == string_view::npos )
            return false;

        // 두 단계 이상 접미사(".modifiers.json")는 마지막 점 뒤만 보면 영영 안 맞는다 — 파일 이름이 "." + 접미사로 끝나는지 본다.
        if ( expected.find( '.' ) != string_view::npos )
        {
            const string_view name = fileName.substr( start );
            if ( name.size() <= expected.size() )
                return false;
            const string_view tail = name.substr( name.size() - expected.size() - 1 );
            return tail.front() == '.' && StringUtil::equals( tail.substr( 1 ), expected, TextCase::IgnoreCase );
        }

        const string_view actual = fileName.substr( dot + 1 );
        return StringUtil::equals( actual, expected, TextCase::IgnoreCase );
    }

    bool PathUtil::hasAnyExtension( string_view fileName, std::initializer_list<string_view> listExtension )
    {
        for ( string_view extension : listExtension )
        {
            if ( hasExtension( fileName, extension ) )
                return true;
        }
        return false;
    }

    string PathUtil::replaceExtension( string_view fileName, string_view extension )
    {
        if ( fileName.empty() )
            return string( extension );

        const size_t dot  = PathRules::findExtensionDot( fileName );
        string_view  base = dot == string_view::npos ? fileName : fileName.substr( 0, dot );

        string_view ext = extension;
        if ( ext.empty() )
            return string( base );

        StringBuilder<constant::buffer::kMax256> sb;
        sb.append( base );
        if ( ext.front() != '.' )
            sb.append( '.' );
        sb.append( ext );
        return sb.toString();
    }

    string_view PathUtil::removeExtension( string_view fileName )
    {
        const size_t dot = PathRules::findExtensionDot( fileName );
        return dot == string_view::npos ? fileName : fileName.substr( 0, dot );
    }

    bool PathUtil::isAbsolutePath( string_view path )
    {
        return PathRules::hasDrivePrefix( path ) || ( path.empty() == false && CharUtil::isPathSeparator( path[0] ) );
    }

    PathKey PathUtil::normalizePath( string_view path )
    {
        string outResult;
        normalizePathInto( path, outResult );
        return PathKey{ std::move( outResult ) };
    }

    void PathUtil::normalizePathInto( string_view path, string& outPath )
    {
        outPath.assign( path.data(), path.size() );
        for ( utf8& ch : outPath )
        {
            ch = foldAssetIDChar( ch );
        }
    }

    string PathUtil::normalizeSeparators( string_view path )
    {
        string outResult{ path };
        StringUtil::replaceChar( outResult, '\\', '/' );
        return outResult;
    }

    string PathUtil::toNativeSeparators( string_view path )
    {
        string outResult{ path };
        StringUtil::replaceChar( outResult, PathRules::kNativeSeparator == '/' ? '\\' : '/', PathRules::kNativeSeparator );
        return outResult;
    }

    bool PathUtil::isSameDiskPath( string_view lhs, string_view rhs )
    {
        // 접은 글 둘을 만들지 않고 글자마다 접어 견준다(반복문 · 프레임마다 부르는 호출처가 부를 때마다 할당 2 번을 냈다).
        return PathRules::isSameFoldedDiskText( PathRules::trimTrailingSlashes( lhs ), PathRules::trimTrailingSlashes( rhs ) );
    }

    bool PathUtil::isSameDiskPath( const ComparableDiskPath& key, string_view path )
    {
        const string_view folded = key.view();
        const string_view text   = PathRules::trimTrailingSlashes( path );
        if ( folded.size() != text.size() )
            return false;
        for ( size_t index = 0; index < text.size(); ++index )
        {
            if ( folded[index] != PathRules::foldDiskPathChar( text[index] ) )
                return false;
        }
        return true;
    }

    bool PathUtil::isSameAssetID( string_view lhs, string_view rhs )
    {
        if ( lhs.size() != rhs.size() )
            return false;
        for ( size_t index = 0; index < lhs.size(); ++index )
        {
            if ( foldAssetIDChar( lhs[index] ) != foldAssetIDChar( rhs[index] ) )
                return false;
        }
        return true;
    }

    string PathUtil::trimTrailingSlashes( string_view path )
    {
        return string{ PathRules::trimTrailingSlashes( path ) };
    }

    string PathUtil::joinPath( string_view root, string_view relative )
    {
        if ( root.empty() )
            return {};
        if ( AbsolutePath::isStrictAbsolute( root ) )
        {
            SW_LOG_ERROR_ID( "File.JoinDiskPath", "joinPath was given the disk path '%#' - join disk paths with AbsolutePath::join", root );
            return {};
        }

        string_view rel = relative;
        while ( rel.empty() == false && CharUtil::isPathSeparator( rel.front() ) )
        {
            rel.remove_prefix( 1 );
        }

        string result{ PathRules::trimTrailingSlashes( root ) };
        if ( rel.empty() == false )
        {
            if ( result.empty() == false && CharUtil::isPathSeparator( result.back() ) == false )
                result.push_back( '/' );
            result.append( rel );
        }
        StringUtil::replaceChar( result, '\\', '/' );
        return result;
    }

    bool PathUtil::hasParentComponent( string_view path )
    {
        bool bFound = false;
        PathRules::forEachComponent( path, [&bFound]( string_view component )
        {
            bFound = component == "..";
            return bFound == false;
        } );
        return bFound;
    }

    bool PathUtil::isPlainFileName( string_view name )
    {
        return name.empty() == false && name != "." && name != ".." && name.find_first_of( "/\\:" ) == string_view::npos && name.find( '\0' ) == string_view::npos;
    }

    bool PathUtil::tryMakePathUnderRoot( string_view root, string_view path, string& outRelative )
    {
        if ( isPathUnderRoot( root, path, RootInclusion::ExcludeRoot ) == false )
            return false;
        // 비교용 글은 구분자 · 대소문자만 접어 원래 글과 길이가 같다. 아래 부분은 원래 철자로 돌려준다.
        // 남은 루트(`/` · `C:/`)는 구분자로 끝나 그 뒤가 곧 아래 부분이다. 그 밖의 루트는 사이 구분자 하나를 건너뛴다.
        const string_view rootText               = PathRules::trimTrailingSlashes( root );
        const bool        bRootEndsWithSeparator = CharUtil::isPathSeparator( rootText.back() );
        outRelative                              = normalizeSeparators( path.substr( rootText.size() + ( bRootEndsWithSeparator ? 0 : 1 ) ) );
        return true;
    }

    bool PathUtil::tryStripFolderPrefix( string_view key, string_view folderKey, string_view& outRest )
    {
        if ( key.size() < folderKey.size() || key.compare( 0, folderKey.size(), folderKey ) != 0 )
            return false;
        if ( key.size() == folderKey.size() )
        {
            outRest = {};
            return true;
        }
        if ( key[folderKey.size()] != '/' )
            return false; // `<folder>x` 는 다른 폴더다
        outRest = key.substr( folderKey.size() + 1 );
        return true;
    }

    bool PathUtil::isPathUnderRoot( string_view root, string_view path, RootInclusion inclusion )
    {
        if ( hasParentComponent( root ) || hasParentComponent( path ) )
            return false; // 글 비교라 `root/../x` 를 안으로 본다. 풀지 않고 거절한다(감사 C-18)
        const ComparableDiskPath rootText = makeComparableDiskPath( root );
        if ( rootText.empty() )
            return false;
        const ComparableDiskPath pathText = makeComparableDiskPath( path );
        return pathText.isAtOrUnderComponent( rootText ) && ( inclusion == RootInclusion::IncludeRoot || pathText != rootText );
    }

    ComparableDiskPath PathUtil::makeComparableDiskPath( string_view path )
    {
        // 할당은 결과 하나다 — 끝 구분자를 뗀 뷰(두 구분자를 다 본다)를 한 번 복사하고 그 자리에서 접는다. 감시 디스패치가 사건마다 부른다.
        string text{ PathRules::trimTrailingSlashes( path ) };
        for ( utf8& ch : text )
        {
            ch = PathRules::foldDiskPathChar( ch );
        }
        return ComparableDiskPath{ std::move( text ) };
    }

} // namespace sw
