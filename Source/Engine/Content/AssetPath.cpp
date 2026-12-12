#include "pch.h"

#include "Engine/Content/AssetPath.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 소문자 · `/` 로 맞추고 빈 칸 · `.` 구간을 지웁니다. `..` · 드라이브 표기(`:`)가 있으면 false 입니다. */
        bool normalizeComponents( string_view text, string& outResult )
        {
            outResult.clear();
            size_t begin = 0;
            while ( begin <= text.size() )
            {
                const size_t separator = text.find_first_of( "/\\", begin );
                const size_t end       = separator == string_view::npos ? text.size() : separator;

                const string_view part       = text.substr( begin, end - begin );
                const bool        bForbidden = part == ".." || part.find( ':' ) != string_view::npos || part.find( '\0' ) != string_view::npos;
                if ( bForbidden )
                    return false;
                if ( part.empty() == false && part != "." )
                {
                    if ( outResult.empty() == false )
                        outResult += '/';
                    for ( const utf8 ch : part )
                    {
                        outResult += StringUtil::toLowerChar( ch );
                    }
                }
                begin = end + 1;
            }
            return true;
        }
    } // namespace
} // namespace sw

namespace sw
{
    optional<AssetPath> AssetPath::tryMake( string_view domain, string_view relative )
    {
        // 절대 경로(`/x` · `\x` · `C:/x`)는 에셋 경로가 아니다 - 앞 구분자를 지워 상대로 바꾸지 않고 거절한다.
        const bool bRooted = relative.empty() == false && ( relative[0] == '/' || relative[0] == '\\' );
        if ( relative.empty() || bRooted )
            return nullopt;

        string     normalizedDomain;
        string     normalizedRelative;
        const bool bNormalized = normalizeComponents( domain, normalizedDomain ) && normalizeComponents( relative, normalizedRelative );
        if ( bNormalized == false || normalizedRelative.empty() )
            return nullopt;

        return AssetPath{ std::move( normalizedDomain ), std::move( normalizedRelative ) };
    }

    bool DomainTable::add( string_view name, int32 priority, bool bCooked )
    {
        // 이름도 에셋 경로와 같은 정규화를 거친다 - 같은 이름이 글자만 달라 둘 들어가지 않게.
        const optional<AssetPath> normalized = AssetPath::tryMake( {}, name );
        if ( normalized.has_value() == false || find( normalized->relative() ) != nullptr )
            return false;

        _listEntry.push_back( Entry{ normalized->relative(), priority, bCooked } );
        return true;
    }

    const DomainTable::Entry* DomainTable::find( string_view name ) const
    {
        for ( const DomainTable::Entry& entry : _listEntry )
        {
            if ( entry._name == name )
                return &entry;
        }
        return nullptr;
    }

    vector<const DomainTable::Entry*> DomainTable::listByPriority() const
    {
        vector<const DomainTable::Entry*> result;
        for ( const Entry& entry : _listEntry )
        {
            size_t position = result.size();
            while ( position > 0 && entry._priority < result[position - 1]->_priority )
            { // 같은 우선순위는 등록 순서를 지킨다
                --position;
            }
            result.insert( result.begin() + position, &entry );
        }
        return result;
    }

    optional<AssetPath> DomainTable::split( string_view reference ) const
    {
        // 정규화한 뒤 가른다 - 대소문자 · 구분자가 달라도 같은 도메인으로 간다.
        const optional<AssetPath> whole = AssetPath::tryMake( {}, reference );
        if ( whole.has_value() == false )
            return nullopt;

        const string&             text  = whole->relative();
        const DomainTable::Entry* pBest = nullptr;
        for ( const DomainTable::Entry& entry : _listEntry )
        {
            const bool bPrefix = text.size() > entry._name.size() && text[entry._name.size()] == '/' && text.compare( 0, entry._name.size(), entry._name ) == 0;
            const bool bLonger = pBest == nullptr || entry._name.size() > pBest->_name.size();
            if ( bPrefix && bLonger )
                pBest = &entry;
        }

        if ( pBest == nullptr )
            return whole;
        return AssetPath::tryMake( pBest->_name, string_view{ text }.substr( pBest->_name.size() + 1 ) );
    }
} // namespace sw
