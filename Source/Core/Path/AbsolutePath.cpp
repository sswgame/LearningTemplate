#include "pch.h"

#include "Core/Path/AbsolutePath.h"

#include "Core/Path/PathRules.h"

namespace sw
{
    namespace
    {
        /** @brief 뿌리 뒤 @p rest 의 구간이 모두 이름인가(빈 구간 · `.` · `..` 가 없다). 빈 글은 참이다(뿌리뿐). */
        bool hasOnlyNamedSegments( string_view rest )
        {
            if ( rest.empty() )
                return true;
            size_t start = 0;
            while ( start <= rest.size() )
            {
                size_t end                  = rest.find( '/', start );
                end                         = end == string_view::npos ? rest.size() : end;
                const string_view component = rest.substr( start, end - start );
                if ( component.empty() || component == "." || component == ".." )
                    return false;
                start = end + 1;
            }
            return true;
        }

        /**
         * @brief 구분자를 `/` 로 맞춘 엄격한 절대 경로 @p path 의 `.` · `..` 구간을 글로 풉니다. 뿌리 위로 올라가면 false 입니다.
         * @details 사람이 적은 `../Cooked` 를 그대로 이으면 포함 판정(`PathText::tryMakePathUnderRoot` — `..` 가 든 경로는 밖으로 본다)이 그 아래 파일을 모두 밖으로 봐
         *          쿠킹 스테이징이 팩에서 통째로 빠졌다. 받는 자리에서 한 번 푼다(언리얼 `FPaths::ConvertRelativePathToFull` 의 `CollapseRelativeDirectories`).
         */
        bool collapseDotSegments( string& path )
        {
            const size_t rootLength = PathRules::getRootLength( path );
            // 대부분의 경로는 이미 정규형이다 — 빈 · `.` · `..` 구간이 없으면 새 글을 만들지 않는다(`toDiskPath` 가 파일마다 부른다).
            if ( hasOnlyNamedSegments( string_view( path ).substr( rootLength ) ) )
                return true;
            string collapsed = path.substr( 0, rootLength );
            size_t start     = rootLength;
            while ( start <= path.size() )
            {
                size_t end = path.find( '/', start );
                end        = end == string::npos ? path.size() : end;
                const string_view component( path.data() + start, end - start );
                start = end + 1;
                if ( component.empty() || component == "." )
                    continue;
                if ( component == ".." )
                {
                    if ( collapsed.size() == rootLength )
                        return false;
                    const size_t slash = collapsed.rfind( '/' );
                    collapsed.resize( slash < rootLength ? rootLength : slash );
                    continue;
                }
                if ( collapsed.size() > rootLength )
                    collapsed.push_back( '/' );
                collapsed.append( component.data(), component.size() );
            }
            path = std::move( collapsed );
            return true;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool AbsolutePath::isStrictAbsolute( string_view path )
    {
        if ( path.empty() || path.find( '\0' ) != string_view::npos )
            return false;

#if defined( SW_PLATFORM_POSIX )
        return path[0] == '/';
#elif defined( SW_PLATFORM_WINDOWS )
        const bool bDriveLetter = ( 'a' <= path[0] && path[0] <= 'z' ) || ( 'A' <= path[0] && path[0] <= 'Z' );
        if ( bDriveLetter )
            return path.size() >= 3 && path[1] == ':' && PathRules::isSeparator( path[2] ); // `C:foo` 는 드라이브 상대다
        // UNC: 구분자 둘 뒤에 서버 이름이 온다. 구분자 하나(`\foo`)는 드라이브 없는 루트라 거절한다.
        return path.size() >= 3 && PathRules::isSeparator( path[0] ) && PathRules::isSeparator( path[1] ) && PathRules::isSeparator( path[2] ) == false;
#else
    #error "Unsupported platform"
#endif
    }

    optional<AbsolutePath> AbsolutePath::tryMake( string_view path )
    {
        if ( isStrictAbsolute( path ) == false )
            return nullopt;

        string normalized{ path };
        for ( utf8& ch : normalized )
        {
            if ( ch == '\\' )
                ch = '/';
        }
        // 같은 파일이 한 글이 되게 만드는 자리에서 정규화한다(언리얼 `FPaths::NormalizeFilename` + `CollapseRelativeDirectories`): 중복 · 끝 `/` 와 `.` · `..` 구간을 푼다.
        // 그러지 않으면 `C:/a//b/` 와 `C:/a/b` 가 다른 경로로 견줘지고 포함 판정이 `..` 를 밖으로 본다. 대소문자는 그대로다(POSIX · 팩은 가린다).
        if ( collapseDotSegments( normalized ) == false )
            return nullopt;
        return AbsolutePath{ std::move( normalized ) };
    }

    optional<AbsolutePath> AbsolutePath::tryResolve( string_view text, const DiskPath& baseDirectory )
    {
        if ( text.empty() )
            return nullopt;
        const bool bAbsolute = isStrictAbsolute( text );
        // 절대도 상대도 아닌 모양 - 드라이브 상대(`C:foo`)와 드라이브 없는 루트(`/foo` · `\foo`, Windows).
        const bool bDriveRelative = text.size() >= 2 && text[1] == ':';
        const bool bRootless      = text[0] == '/' || text[0] == '\\';
        if ( bAbsolute == false && ( bDriveRelative || bRootless ) )
            return nullopt;
        string joined;
        if ( bAbsolute == false )
        {
            joined = baseDirectory.str();
            joined.push_back( '/' );
        }
        joined.append( text.data(), text.size() );
        return tryMake( joined ); // `.` · `..` 는 `tryMake` 가 푼다
    }

    string DiskPath::makeJoinedText( string_view relative ) const
    {
        if ( _path.empty() || relative.find( '\0' ) != string_view::npos )
            return {};
        const size_t rootLength = PathRules::getRootLength( _path );
        string       joined     = _path;
        while ( joined.size() > rootLength && joined.back() == '/' )
        {
            joined.pop_back();
        }
        const size_t floorLength = joined.size(); // `..` 는 이 길이 밑으로 내려가지 못한다(상위 탈출)
        joined.reserve( joined.size() + 1 + relative.size() );
        size_t start = 0;
        while ( start <= relative.size() )
        {
            size_t end                  = relative.find_first_of( "/\\", start );
            end                         = end == string_view::npos ? relative.size() : end;
            const string_view component = relative.substr( start, end - start );
            start                       = end + 1;
            if ( component.empty() || component == "." )
                continue;
            if ( component == ".." )
            {
                if ( joined.size() <= floorLength )
                    return {};
                const size_t slash = joined.rfind( '/' );
                joined.resize( slash < floorLength ? floorLength : slash );
                continue;
            }
            if ( joined.back() != '/' )
                joined.push_back( '/' );
            joined.append( component.data(), component.size() );
        }
        return joined;
    }

    string DiskPath::makeParentText() const
    {
        const size_t parentLength = PathRules::findParentLength( _path );
        return parentLength == string_view::npos ? string{} : _path.substr( 0, parentLength );
    }

    string DiskPath::makeTextWithSuffix( string_view suffix ) const
    {
        if ( _path.empty() || _path.back() == '/' || suffix.find_first_of( string_view( "/\\\0", 3 ) ) != string_view::npos )
            return {}; // 빈 경로 · 끝이 구분자(뿌리 · 폴더 표기 — 이름이 없다) · 성분을 바꾸는 접미사
        string appended;
        appended.reserve( _path.size() + suffix.size() );
        appended.append( _path ).append( suffix.data(), suffix.size() );
        return appended;
    }

    string DiskPath::makeTextWithoutExtension() const
    {
        const size_t dot = PathRules::findExtensionDot( _path );
        if ( dot == string_view::npos )
            return _path;
        // 점으로 시작하는 이름은 이름 전체가 확장자라(PathRules) 떼면 폴더가 남는다. 끝 구분자는 형식 경로의 꼴대로 뗀다.
        return string( PathRules::trimTrailingSlashes( string_view( _path ).substr( 0, dot ) ) );
    }
} // namespace sw
