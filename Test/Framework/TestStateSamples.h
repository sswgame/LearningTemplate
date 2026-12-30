/**
 * @file TestStateSamples.h
 * @brief 상태 코덱을 낸 값 형식의 비어 있지 않은 견본입니다. 형식을 모르는 층의 전수 테스트(`StateHashTest.EveryStateFieldChangesTheHash`)가 형식 이름으로 찾는다.
 * @details 빈 값의 바이트를 한 바이트 뒤집어서는 다른 값이 되지 않는 코덱이 있다. 빈 목록(`GameFlags`)은 수 칸만 남아 뒤집으면 없는 항목을 읽고,
 *          초기화 전 격자(`LandRegistry`)는 크기를 바꿔 읽어도 다시 쓴 바이트가 같다. 그런 형식은 그 형식을 아는 층의 테스트가 견본을 올린다.
 *          테스트 틀이라 Engine 이미지(Core)에 하나만 있고, 다른 이미지의 정적 등록자가 내보낸 함수로 올린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/StaticAutoRegister.h"

namespace sw::test
{
    /** @brief 값 형식 하나의 견본입니다. */
    struct StateSample
    {
        /** @brief `SW_TEST_STATE_SAMPLE` 이 두는 정적 등록자입니다. */
        using AutoRegister = SubscribeAutoRegister<StateSample, const StateSample*>;

        using FillFunction = void ( * )( void* pValue );

        const utf8*  _pTypeName; ///< 값 형식의 정규 이름(`PropertyInfo::_typeName` 과 같은 글)
        FillFunction _pFill;     ///< 그 형식의 값을 빈 값과 바이트가 다른 견본으로 바꾼다

    /** @brief 견본을 올리고 그 등록을 소유하는 구독을 돌려줍니다(정적 등록자가 든다. 올린 이미지가 내려가면 풀린다). 같은 형식 이름이 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] SW_API static Subscription subscribe( const StateSample* pSample );
        /** @brief @p typeName 형식의 견본입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] SW_API static const StateSample* findStateSample( string_view typeName );
    };
} // namespace sw::test

namespace sw
{
    /** @brief `SW_TEST_STATE_SAMPLE` 이 정적 이름의 앞머리로 쓰는 한 낱말 이름입니다(`##` 는 `A::B` 를 잇지 못한다). */
    using TestStateSample = test::StateSample;
} // namespace sw

/** @brief 값 형식 @p typeName(정규 이름 글)의 견본 함수 @p pFill 을 올립니다(.cpp 파일 범위). @p id 는 TU 안에서 겹치지 않는 식별자입니다. */
#define SW_TEST_STATE_SAMPLE( id, typeName, pFill ) SW_STATIC_REGISTRATION( TestStateSample, id, typeName, pFill )
