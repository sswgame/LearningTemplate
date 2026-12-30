/**
 * @file CurveDef.h
 * @brief 게임 데이터의 곡선 원소(`<Curve><Key time="0" value="0.5"/></Curve>`)를 칸으로 받는 형식입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Curve/FloatCurve.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 곡선 원소의 `<Key>` 한 줄입니다. 칸은 `FloatCurveKey` 의 것이고, 보간을 적지 않으면 직선이다(엔진 형식의 초기값은 Cubic). */
    REFLECT()
    struct SW_GAME_API CurveKeyDef : public FloatCurveKey
    {
        REFLECT_BODY();

        CurveKeyDef();
    };

    /**
     * @brief 곡선 원소 하나입니다. 정의의 칸이면 `PROPERTY( ChildElement, Name = "Curve" ) CurveDef _curve{};` 로 둡니다.
     * @code
     *     <Curve><Key time="0" value="0.5"/><Key time="600" value="2" interpolation="Cubic"/></Curve>
     * @endcode
     */
    REFLECT()
    struct SW_GAME_API CurveDef
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Key" )
        vector<CurveKeyDef> _listKey{};

        /**
         * @brief 읽은 키로 @p outCurve 를 만듭니다. 키를 시각 순으로 세우고 자동 접선 키는 이웃 키로 센다. 키가 없으면 빈 곡선이다(곡선을 쓰는 쪽이 대체값을 쓴다).
         * @details 값이 @p minValue 아래면 자르지 않고 오류(`GameData.CurveKeyBelowMinimum`)를 적고 false 이며 @p outCurve 는 빈 곡선이다.
         */
        [[nodiscard]] bool rebuildCurve( float32 minValue, FloatCurve& outCurve, ValidationContext& context ) const;
    };
} // namespace sw
