#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        /**
         * @brief @p text 의 @p inoutCursor 부터 다음 '.' 까지를 정수로 읽고 커서를 그 뒤로 옮깁니다. 숫자가 아닌 글자를 만나면 그 항목은 거기까지 읽은 값입니다.
         * @details 앞 숫자 열이 uint64 를 넘으면 가장 큰 값으로 본다(감아 읽으면 더 높은 빌드가 낮게 비교된다).
         */
        uint64 readBuildPart( string_view text, size_t& inoutCursor )
        {
            const size_t      dot  = text.find( '.', inoutCursor );
            const size_t      end  = dot == string_view::npos ? text.size() : dot;
            const string_view part = text.substr( inoutCursor, end - inoutCursor );
            uint64            value{ 0 };
            string_view       rest;
            if ( StringUtil::parseDecimalPrefix( part, value, rest ) == false )
                value = part.empty() == false && StringUtil::isDigitChar( part.front() ) ? std::numeric_limits<uint64>::max() : 0;
            inoutCursor = end < text.size() ? end + 1 : end;
            return value;
        }
    } // namespace
} // namespace sw

namespace sw
{
    int32 AccountClientInfo::compareBuildTo( string_view otherBuild ) const
    {
        const string_view left        = _build;
        const string_view right       = otherBuild;
        size_t            leftCursor  = 0;
        size_t            rightCursor = 0;
        while ( leftCursor < left.size() || rightCursor < right.size() )
        {
            const uint64 leftPart  = readBuildPart( left, leftCursor );
            const uint64 rightPart = readBuildPart( right, rightCursor );
            if ( leftPart != rightPart )
                return leftPart < rightPart ? -1 : 1;
        }
        return 0;
    }

    bool AccountUtil::isValidLowerToken( string_view text, int32 maxSize )
    {
        return StringUtil::isTokenText( text, maxSize, "_" );
    }
} // namespace sw
