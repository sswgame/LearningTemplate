/**
 * @file EditorCheckedName.h
 * @brief 코드가 쓸 수 있는 이름을 목록으로 정해 둔 이름 형(`EditorCheckedName`)입니다 — 아이콘 이름(`EditorIconName`) · 테마 키(`EditorThemeColorKey` · `EditorThemeMetricKey`)가 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

namespace sw::editor
{
    /**
     * @class EditorCheckedName
     * @brief 목록 @p TList(`kArrName`)에 있는 이름 하나입니다. 이름마다의 매크로(`SW_EDITOR_ICON_NAME` · `SW_THEME_COLOR_KEY` …)만 만든다.
     * @details 목록에 없는 리터럴은 컴파일되지 않는다. 목록은 configure 때 데이터 표에서 만든 생성 헤더다(`sw/config/Editor*.gen.h`). 실행 때 읽은 표는 기동할 때 목록과 대조한다.
     */
    template <typename TList>
    class EditorCheckedName
    {
    public:
        using List = TList;

        static constexpr uint32 kCount = static_cast<uint32>( SW_COUNT_OF( TList::kArrName ) );

        constexpr EditorCheckedName() = default;

        /** @brief @p pName 의 번호입니다. 없으면 `kCount` 입니다. */
        static constexpr uint32 findIndex( const utf8* pName )
        {
            for ( uint32 index = 0; index < kCount; ++index )
            {
                const utf8* pListed = TList::kArrName[index];
                uint32      cursor{ 0 };
                while ( pListed[cursor] != 0 && pListed[cursor] == pName[cursor] )
                {
                    ++cursor;
                }
                if ( pListed[cursor] == pName[cursor] )
                    return index;
            }
            return kCount;
        }

        template <uint32 kIndex>
        static constexpr EditorCheckedName makeAt()
        {
            static_assert( kIndex < kCount, "the name is not in the list of names code may use (TList::kArrName) - add it to the data table the list is generated from" );
            return EditorCheckedName{ kIndex };
        }

        /** @brief 목록 @p kIndex 번째 이름의 키입니다. 그릴 때마다 찾는 자리(`SW_THEME_COLOR` · `SW_EDITOR_ICON`)가 이름마다 한 번만 intern 한다. */
        template <uint32 kIndex>
        static const hashed_string& internAt()
        {
            static_assert( kIndex < kCount, "the name is not in the list of names code may use (TList::kArrName) - add it to the data table the list is generated from" );
            static const hashed_string s_key{ TList::kArrName[kIndex] };
            return s_key;
        }

        /** @brief 이름 글입니다. 비었으면 nullptr 입니다. */
        constexpr const utf8* c_str() const { return _index < kCount ? TList::kArrName[_index] : nullptr; }
        constexpr bool        isEmpty() const { return kCount <= _index; }

        /**
         * @brief 이 이름의 intern 키입니다. 비었으면 빈 키입니다.
         * @details 목록 전체를 처음 부를 때 한 번 intern 한다. 런타임에 고른 키(등록 줄 · 열거자 · 비주얼라이저)가 부를 때마다 글을 해시하고 intern 표(잠금)를 찾지 않게 한다.
         */
        const hashed_string& getInterned() const
        {
            static const array<hashed_string, kCount + 1> s_arrKey = []
            {
                array<hashed_string, kCount + 1> arrKey{}; // 마지막 칸은 빈 키다
                for ( uint32 index = 0; index < kCount; ++index )
                {
                    arrKey[index] = hashed_string{ TList::kArrName[index] };
                }
                return arrKey;
            }();
            return s_arrKey[_index];
        }

    private:
        constexpr explicit EditorCheckedName( uint32 index )
            : _index{ index }
        {
        }

    private:
        uint32 _index{ kCount }; ///< 목록 번호. `kCount` 면 빈 이름이다
    };
} // namespace sw::editor
