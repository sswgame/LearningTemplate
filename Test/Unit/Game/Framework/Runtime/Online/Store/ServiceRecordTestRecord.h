/**
 * @file ServiceRecordTestRecord.h
 * @brief 레코드 판 패치 사슬 단위 테스트(`TestServiceRecordUtil.cpp`)의 레코드 타입입니다 — 판 1 레코드와 판 0 의 옛 모양.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 판 0 레코드의 옛 모양입니다 — 체력을 정수 `_hp` 로 실었다. 패치(`ServiceRecordUtil::upgradeRecordBody`)가 이 모양으로 옛 본문을 읽는다. */
    REFLECT()
    struct ServiceRecordTestShape0
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp = 0;
    };

    /** @brief 판 1 레코드입니다. 체력이 실수 `_health` 로 뜻이 바뀌어 판을 올렸다. */
    REFLECT( Version = 1 )
    struct ServiceRecordTestRecord
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _health = 0.0f;

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 범위가 선언된 레코드입니다(`ServiceRecordCodecTest` — 범위 밖 값은 쓰지 않는다). */
    REFLECT()
    struct ServiceRecordTestRanged
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 10 )
        int32 _count = 0;

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 읽기 검사(`REFLECT( ReadValidate )`)가 있는 레코드입니다 — 홀수 개수는 손상이다. 쓰기는 검사하지 않아 테스트가 틀린 바이트를 만들 수 있다. */
    REFLECT( ReadValidate = validateCount )
    struct ServiceRecordTestChecked
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count = 0;

        ServiceRecordUnknownFields _unknownProperties{};

        void validateCount( ValidationContext& context ) const
        {
            if ( _count % 2 != 0 )
                context.addError( "odd count" );
        }
    };
} // namespace sw
