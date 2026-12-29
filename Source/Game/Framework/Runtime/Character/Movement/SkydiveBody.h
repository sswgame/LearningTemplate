/**
 * @file SkydiveBody.h
 * @brief 낙하(자유 낙하 → 낙하산 → 착지)의 공용 계산입니다. 3D 캐릭터 이동 상태(`CharacterTraversalDef::step`)와 배틀로얄 낙하가 같은 수치 형식 · 같은 속도 계산을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StateIO;

    /** @brief 낙하 설정입니다. 속도는 m/s 입니다. */
    REFLECT()
    struct SW_GAME_API SkydiveDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1 )
        float32 _freeFallSpeed{ 50.0f }; ///< 자유 낙하의 수직 속도
        PROPERTY( Name = "freeFallHorizontal", Min = 0.0 )
        float32 _freeFallHorizontalSpeed{ 20.0f }; ///< 자유 낙하 중 최대 수평 속도
        PROPERTY( Min = 0.1 )
        float32 _parachuteSpeed{ 5.0f }; ///< 낙하산의 수직 속도
        PROPERTY( Name = "parachuteHorizontal", Min = 0.0 )
        float32 _parachuteHorizontalSpeed{ 8.0f }; ///< 낙하산의 최대 수평 속도
        PROPERTY( Min = 0.0 )
        float32 _autoOpenHeight{ 100.0f }; ///< 땅 위 이 높이에서 낙하산이 저절로 펴진다
    };

    /** @brief 낙하 단계입니다. */
    ENUM()
    enum class SkydivePhase : uint8
    {
        FreeFall = 0,
        Parachute,
        Landed,
        Count,
    };

    /**
     * @class SkydiveBody
     * @brief 한 사람의 낙하입니다. 위치는 (x, 높이, z) 이고 땅 높이는 하나로 둡니다(게임이 착지 지점의 땅 높이를 넘깁니다).
     * @details 조종 방향(길이 ≤ 1)에 단계의 수평 속도를 곱해 옮겨 간다(`computeVelocity`). 땅 위 `_autoOpenHeight` 에 닿으면 낙하산이 저절로 펴진다(그 전에 손으로 펼 수도 있다).
     *          걸음을 경계에서 나눠 적분하므로 같은 조종이면 `predictLanding` 과 같은 위치에 내린다.
     */
    class SW_GAME_API SkydiveBody
    {
    public:
        SkydiveBody();

        void initialize( const SkydiveDef& settings, const float3& position, float32 groundHeight );
        /** @brief 낙하산을 폅니다. 자유 낙하 중이 아니면 false 를 반환합니다. */
        [[nodiscard]] bool tryOpenParachute();
        /** @brief @p steer 방향(수평이며 길이는 1로 자른다)으로 조종하며 떨어집니다. */
        void update( float32 deltaTime, const float2& steer );
        /** @brief 위치 · 땅 높이 · 단계를 그대로 싣습니다(읽기 · 쓰기 한 본문). 수치(`_settings`)는 카탈로그 것이라 싣지 않는다. 읽기 전에 `initialize` 로 같은 수치를 넣는다. */
        void serializeState( StateIO& io );

        /** @brief @p stage 의 속도(수직은 아래가 음수)입니다. 착지했으면 0 입니다. */
        static float3 computeVelocity( const SkydiveDef& settings, const float2& steer, SkydivePhase stage );

        const float3& getPosition() const { return _position; }
        SkydivePhase  getStage() const { return _stage; }
        bool          isLanded() const { return _stage == SkydivePhase::Landed; }
        float3        predictLanding( const float2& steer ) const { return predictLanding( _settings, _position, _groundHeight, steer, _stage ); }

    private:
        /** @brief 지금부터 @p steer 로 계속 조종하면 내릴 위치(높이는 땅 높이)를 예측합니다. */
        static float3 predictLanding( const SkydiveDef& settings, const float3& position, float32 groundHeight, const float2& steer, SkydivePhase stage );

    private:
        SkydiveDef   _settings;
        float3       _position;
        float32      _groundHeight;
        SkydivePhase _stage;
    };
} // namespace sw
