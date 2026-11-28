/**
 * @file MapUtil.h
 * @brief 키 → 값 맵(`sw::map` · `std::map` · `unordered_map`)에 쓰는 도우미입니다. 전부 static 템플릿이고 특정 맵 타입에 묶이지 않습니다.
 * @details 컨테이너에 멤버를 붙이지 않는다(`SW_ENABLE_STL_CONTAINER` 로 std 와 바꿔 끼운다). 값이 드문 정수 키(키 번호 · 스캔 코드 · 프로토콜 번호)의
 *          고정 표는 함수 안 `static const` 지역으로 두고 `makeUniqueKeyMap` 으로 만든다. 첫 호출에 만들어지므로 정적 초기화 차례에 걸리지 않는다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"

namespace sw
{
    /**
     * @struct MapUtil
     * @brief 표준 map 에 없는 연산(겹침을 거절하는 표 만들기 · 값 포인터 찾기)을 모은 도우미입니다.
     */
    struct MapUtil
    {
        /**
         * @brief 줄 목록으로 @p TMap 을 만듭니다. 같은 키가 두 줄이면 단언하고 먼저 온 줄을 남깁니다(맵의 초기화 리스트 생성은 겹친 줄을 조용히 버린다).
         * @details 줄은 `std::pair` 로 받는다. `sw::pair` 의 전달 생성자는 중괄호로 키를 채워, `{ 0x1C, … }` 같은 int 상수가 uint32 키로 좁혀지는 데서 컴파일이 멈춘다.
         *          `static const auto s_mapKey = MapUtil::makeUniqueKeyMap<map<uint32, Key>>( { { 0x1C, Key::NumpadEnter }, … } );` — 줄 차례는 읽기 좋은 대로 둔다.
         */
        template <typename TMap>
        [[nodiscard]] static TMap makeUniqueKeyMap( std::initializer_list<std::pair<typename TMap::key_type, typename TMap::mapped_type>> listRow )
        {
            TMap   result;
            size_t rowIndex = 0;
            for ( const auto& row : listRow )
            {
                const bool bInserted = result.try_emplace( row.first, row.second ).second;
                SW_LOW_LEVEL_ASSERT( bInserted, "map table row %zu repeats a key of an earlier row", rowIndex );
                ++rowIndex;
            }
            return result;
        }

        /** @brief @p source 에서 @p key 의 값 주소입니다. 없으면 nullptr 입니다. 주소는 맵을 고치면 무효다. */
        template <typename TMap, typename K>
        [[nodiscard]] static const typename TMap::mapped_type* findValue( const TMap& source, const K& key )
        {
            const auto iter = source.find( key );
            return iter != source.end() ? std::addressof( iter->second ) : nullptr;
        }
    };
} // namespace sw
