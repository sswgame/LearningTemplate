/**
 * @file LevelProgress.h
 * @brief 경험치 곡선(공식 또는 테이블)과 레벨 진행입니다. 경험치를 더하면 몇 레벨이 올랐는지 계산하고, 최고 레벨에서 멈춥니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class ValidationContext;
    class Archive;
    class XMLNode;

    /** @brief 경험치 곡선 공식(`<ExperienceCurve maxLevel base exponent linear>`)의 칸입니다. 곡선이 지금 값으로 채운 뒤 읽는다 — 적지 않은 칸은 생성자의 초기값이다. */
    REFLECT()
    struct SW_GF_API ExperienceCurveParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0 )
        float32 _base{ 0.0f };
        PROPERTY()
        float32 _exponent{ 0.0f };
        PROPERTY()
        float32 _linear{ 0.0f };
        PROPERTY( Min = 1 )
        int32 _maxLevel{ 1 };
    };

    /** @brief 경험치 표의 한 줄(`<Level xp>`)입니다. */
    REFLECT()
    struct SW_GF_API ExperienceLevelParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _xp{ 1 };
    };

    /**
     * @class ExperienceCurve
     * @brief 레벨 L 에서 L+1 로 오르는 데 필요한 경험치입니다. 테이블이 있으면 테이블 값을 쓰고, 없으면 `base × L^exponent + linear × L`(반올림)로 계산합니다.
     * @details XML 은 `<ExperienceCurve maxLevel="50" base="100" exponent="1.5" linear="0"/>` 또는 `<ExperienceCurve><Level xp="100"/>...</ExperienceCurve>` 형식이다.
     *          테이블은 레벨 1 부터 차례로 적으며, 테이블 길이 + 1 이 최고 레벨이다.
     */
    class SW_GF_API ExperienceCurve
    {
    public:
        ExperienceCurve();

        /** @brief 공식을 정합니다. @p base 가 음수이거나 @p maxLevel 이 1 미만이면 오류를 남기고 false 입니다(조용히 맞추지 않습니다). */
        [[nodiscard]] bool setFormula( float32 base, float32 exponent, float32 linear, int32 maxLevel );
        void               setTable( const vector<int64>& listXPToNext );
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName = {} );
        /** @brief 표(`<Level xp>`) 또는 공식 속성을 읽습니다. 깨진 값 · 범위 밖 값이면 오류를 남기고 곡선을 바꾸지 않은 채 false 입니다. */
        [[nodiscard]] bool loadFromXML( const XMLNode& node, ValidationContext& context );

        /** @brief @p level 에서 다음 레벨까지 필요한 경험치입니다. 최고 레벨이면 0 입니다. */
        int64 getXPToNext( int32 level ) const;
        /** @brief 레벨 1 에서 @p level 이 되기까지 필요한 경험치의 합입니다. */
        int64 computeTotalXP( int32 level ) const;
        /** @brief 누적 경험치 @p totalXP 로 닿은 레벨입니다(`computeTotalXP` 의 역, 최고 레벨에서 멈춘다). 누적만 저장하는 쪽(길드 · 몬스터)이 쓴다. */
        int32 computeLevel( int64 totalXP ) const;
        int32 getMaxLevel() const { return _maxLevel; }

    private:
        vector<int64> _listXPToNext;
        float32       _base;
        float32       _exponent;
        float32       _linear;
        int32         _maxLevel;
    };
} // namespace sw

namespace sw
{
    /** @brief 캐릭터, 직업, 무기 숙련 중 하나의 레벨입니다. 상태는 리플렉션 상태 칸이고(`StateIO::reflected`) 범위는 칸의 `PROPERTY( Min )` 입니다. */
    REFLECT()
    class SW_GF_API LevelProgress
    {
    public:
        REFLECT_BODY();

        /** @brief 경험치를 더하고 오른 레벨 수를 반환합니다. 최고 레벨이면 경험치는 0 에 머뭅니다. */
        int32 addXP( const ExperienceCurve& curve, int64 amount );
        /** @brief 레벨을 정합니다. 세이브와 치트에 씁니다. 경험치는 0 이 됩니다. */
        void setLevel( const ExperienceCurve& curve, int32 level );
        /** @brief 이 레벨 안에서 찬 비율(0..1)입니다. 최고 레벨이면 1 이며, 경험치 막대에 씁니다. */
        float32 computeRatio( const ExperienceCurve& curve ) const;

        int32 getLevel() const { return _level; }
        int64 getXP() const { return _xp; }
        int64 getTotalXP() const { return _totalXP; }

        /**
         * @brief xp, 총 xp, 레벨을 씁니다(리플렉션 상태 칸). 곡선은 호출하는 쪽이 줍니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 데이터가 깨졌거나 범위 밖이면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        PROPERTY( RuntimeState, Min = 0 )
        int64 _xp{ 0 }; ///< 이 레벨 안에서 모은 경험치
        PROPERTY( RuntimeState, Min = 0 )
        int64 _totalXP{ 0 }; ///< 누적한 전체 경험치
        PROPERTY( RuntimeState, Min = 1 )
        int32 _level{ 1 };
    };
} // namespace sw
