#include "pch.h"

#include "Dev/Tools/Diagnostics/TimeLabelFolder.h"

#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /**
         * @brief `reserveUniquePath` 가 지은 두 이름의 차례입니다. @p left 가 앞이면 true 입니다.
         * @details 숫자 묶음은 수로, 나머지는 글자로 견준다(자연 순서) — 꼬리 번호 `-10` 이 `-9` 뒤이고, 꼬리 없는 이름이 `-2` 앞이다. 0 을 채운 시각 줄기(`yyyyMMdd-HHmmss`)는 글자 순과 같다.
         */
        bool isNameBefore( string_view left, string_view right )
        {
            const auto takeDigits = []( string_view text, size_t& inoutIndex )
            {
                const size_t begin = inoutIndex;
                while ( inoutIndex < text.size() && CharUtil::isDigit( text[inoutIndex] ) )
                {
                    ++inoutIndex;
                }
                string_view digits = text.substr( begin, inoutIndex - begin );
                while ( digits.size() > 1 && digits.front() == '0' )
                {
                    digits.remove_prefix( 1 );
                }
                return digits;
            };
            size_t leftIndex  = 0;
            size_t rightIndex = 0;
            while ( leftIndex < left.size() && rightIndex < right.size() )
            {
                if ( CharUtil::isDigit( left[leftIndex] ) && CharUtil::isDigit( right[rightIndex] ) )
                {
                    // 앞 0 을 뗀 숫자 묶음은 길이 → 글자 순이 수의 크기 순이다(넘침 없이 견준다).
                    const string_view leftDigits  = takeDigits( left, leftIndex );
                    const string_view rightDigits = takeDigits( right, rightIndex );
                    if ( leftDigits.size() != rightDigits.size() )
                        return leftDigits.size() < rightDigits.size();
                    if ( leftDigits != rightDigits )
                        return leftDigits < rightDigits;
                    continue;
                }
                if ( left[leftIndex] != right[rightIndex] )
                    return left[leftIndex] < right[rightIndex];
                ++leftIndex;
                ++rightIndex;
            }
            return left.size() - leftIndex < right.size() - rightIndex; // 앞이 같으면 짧은 쪽(꼬리 없는 이름)이 앞이다
        }
    } // namespace

    AbsolutePath TimeLabelFolder::findLatest( const AbsolutePath& root )
    {
        vector<AbsolutePath> listFolder;
        if ( FileUtil::collectFolders( root, listFolder, ScanDepth::TopOnly ) == false || listFolder.empty() )
            return {};
        return *std::max_element( listFolder.begin(), listFolder.end(), []( const AbsolutePath& left, const AbsolutePath& right )
        { return isNameBefore( PathUtil::getFileNamePart( left.str() ), PathUtil::getFileNamePart( right.str() ) ); } );
    }
} // namespace sw
