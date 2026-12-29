/**
 * @file StructRows.h
 * @brief 멤버가 모두 한 줄 형식인 구조체를 선언 순서의 줄 배열로 봅니다(`StructRows`).
 * @details 종류마다 한 줄인 표를 "서수 열거 + 열거자를 열쇠로 든 표" 두 곳에 적지 않는다. 줄을 이름 있는 멤버로 선언하면 그 한 줄이 이름과 값을 함께 낸다:
 *          `struct GPUCullShader { ComputeShaderBuffer _instances{ "g_Instances" }; … };`. 줄 하나는 멤버 이름으로 읽고(`shader._instances` — 없는 줄은 컴파일 오류),
 *          모든 줄은 `StructRows::view` 로 돈다. 줄마다의 값 배열을 따로 둔 자리는 `StructRows::getIndex( rows, &T::_member )` 로 줄 번호를 얻는다.
 *          언리얼 셰이더 매개변수 구조체의 멤버 · 유니티 `Shader.PropertyToID` 상수처럼 이름 있는 선언 하나가 정본이다.
 *          종류가 데이터 글 · 저장 값 · `switch` 에 쓰이는 열거면 이 형식이 아니라 `EnumArray` 다(Core/Container/EnumArray.h).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"

#include <type_traits>

namespace sw
{
    /**
     * @struct StructRows
     * @brief 구조체 @p TStruct 의 멤버들을 줄 @p TRow 의 배열로 봅니다. 멤버는 모두 @p TRow 이거나 @p TRow 에 멤버를 더하지 않은 파생 형식이어야 합니다.
     * @details 표준 배치 구조체의 첫 멤버 주소는 구조체 주소와 같고, 크기 · 정렬이 같은 멤버는 빈틈없이 이어진다. 크기가 줄의 배수가 아니거나 정렬이 다르면 컴파일이 멈춘다
     *          (줄이 아닌 멤버를 섞은 구조체). 정적 멤버(`static constexpr`)는 줄이 아니다.
     */
    template <typename TStruct, typename TRow>
    struct StructRows
    {
        static_assert( std::is_standard_layout_v<TStruct> && alignof( TStruct ) == alignof( TRow ) && sizeof( TStruct ) % sizeof( TRow ) == 0,
                       "StructRows needs a standard-layout struct whose members are all rows of one type" );

        static constexpr size_t kCount = sizeof( TStruct ) / sizeof( TRow );

        /** @brief @p rows 의 멤버들입니다(선언 순서). */
        [[nodiscard]] static span<const TRow> view( const TStruct& rows ) noexcept
        {
            return span<const TRow>{ reinterpret_cast<const TRow*>( &rows ), kCount };
        }

        /** @brief 줄 배열 하나입니다. 배열은 값으로 돌려줄 수 없어 감싼다(`copy`). */
        struct RowArray
        {
            TRow _arrRow[kCount];
        };

        /** @brief @p rows 의 멤버들을 복사한 줄 배열입니다(선언 순서). `view` 와 달리 상수식이라 줄끼리의 검사(겹침 · 범위)를 static_assert 로 겁니다. 포인터를 든 줄은 상수식이 되지 않는다. */
        [[nodiscard]] static constexpr RowArray copy( const TStruct& rows ) noexcept { return __builtin_bit_cast( RowArray, rows ); }

        /** @brief @p rows 의 멤버 @p pMember 가 몇째 줄인지입니다. */
        template <typename TMember>
        [[nodiscard]] static size_t getIndex( const TStruct& rows, TMember TStruct::* pMember ) noexcept
        {
            static_assert( ( std::is_same_v<TMember, TRow> || std::is_base_of_v<TRow, TMember> ) && sizeof( TMember ) == sizeof( TRow ), "StructRows::getIndex needs a row member" );
            // 멤버와 구조체는 언어 규칙으로 한 배열이 아니라 두 줄 포인터를 바로 빼지 않는다. 바이트 주소의 차이를 줄 크기로 나눈다.
            return static_cast<size_t>( reinterpret_cast<uintptr_t>( &( rows.*pMember ) ) - reinterpret_cast<uintptr_t>( &rows ) ) / sizeof( TRow );
        }
    };
} // namespace sw
