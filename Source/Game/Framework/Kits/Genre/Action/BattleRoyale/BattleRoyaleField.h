/**
 * @file BattleRoyaleField.h
 * @brief 판 위의 위험 지대(던진 투척물 · 연막 · 화염 · 폭격 구역)와 겨누기 · 방향 계산입니다. 씬을 모르는 규칙이라 그대로 테스트한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DeterministicRandom32;
    struct Radians;

    /** @brief 위험 지대 하나입니다. `_delay` 가 남은 동안은 날아가는 중(폭격은 경고)이고, 그 뒤 `_lifetime` 동안 남습니다. */
    REFLECT()
    struct BattleRoyaleHazard
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY()
        float32 _radius{ 0.0f };
        PROPERTY()
        float32 _damage{ 0.0f };
        PROPERTY( Units = s )
        Duration _delay{};
        PROPERTY( Units = s )
        Duration _lifetime{}; ///< 연막 · 화염 · 폭격이 남는 시간(섬광은 가장 긴 실명 시간)
        PROPERTY( Units = s )
        Duration _interval{}; ///< 폭격의 포탄 사이
        PROPERTY( Units = s )
        Duration _sinceBlast{};
        PROPERTY()
        float32 _blastRadius{ 0.0f }; ///< 폭격 포탄 하나의 반지름
        PROPERTY()
        int32 _owner{ constant::invalid_index::kInt32 }; ///< 던진 사람(환경이면 −1)
        PROPERTY()
        BattleRoyaleHazardType _type{ BattleRoyaleHazardType::Frag };

        bool isWaiting() const { return _delay > Duration::zero(); }
    };

    /** @brief 이번 걸음에 터진 것 하나입니다. 게임이 사람 · 차에 적용합니다. */
    struct BattleRoyaleBlast
    {
        float2                 _position{};
        float32                _radius{ 0.0f };
        float32                _damage{ 0.0f };
        Duration               _duration{}; ///< 섬광의 가장 긴 실명 시간
        int32                  _owner{ constant::invalid_index::kInt32 };
        BattleRoyaleHazardType _type{ BattleRoyaleHazardType::Frag };
    };

    /** @brief 위험 지대의 걸음 · 연막 가림 · 탄도 배율 · 방향 계산입니다. */
    struct SW_KIT_API BattleRoyaleField
    {
        static BattleRoyaleHazard makeThrown( const BattleRoyaleThrowableDef& def, const float2& target, int32 owner );
        static BattleRoyaleHazard makeBombing( const BattleRoyaleBombingDef& def, const float2& center );
        /** @brief 시간을 흘려 터진 것을 @p outListBlast 에 더하고, 끝난 지대를 지웁니다. 폭격 지점은 @p random 이 고릅니다. */
        static void step( vector<BattleRoyaleHazard>& inoutListHazard, float32 deltaTime, DeterministicRandom32& random, vector<BattleRoyaleBlast>& outListBlast );
        /** @brief @p from 에서 @p to 사이를 연막이 가리면 true 입니다. */
        static bool isSightBlocked( const vector<BattleRoyaleHazard>& listHazard, const float2& from, const float2& to );

        /** @brief 판 좌표의 요(라디안, +Y 에서 +X 로)의 앞 방향입니다. */
        static float2  computeForward( float32 yaw );
        static float2  computeRight( float32 yaw );
        static float32 computeYaw( const float2& direction );
        /**
         * @brief 빗나간 거리가 맞힘에 주는 배율(0..1)입니다. 영점 거리 @p zeroDistance(0 = 영점 없음)로 겨눴을 때 남는 낙차와 조준 오차 @p aimError(퍼짐 · 흔들림)를 합친 것이 표적 반높이를 넘을수록 줍니다.
         * @details 탄속 0(히트스캔)이면 낙차가 없고 조준 오차만 남습니다. 엎드린 표적은 반높이가 낮아 더 빨리 줍니다.
         */
        static float32 computeBallisticScale( float32 distance, float32 speed, float32 gravityScale, float32 zeroDistance, Radians aimError, bool bTargetProne );
        /** @brief @p from 에서 본 @p to 의 8 방위 이름(N, NE …)입니다. 판 좌표 +Y 가 북쪽입니다. */
        static const utf8* computeCompass( const float2& from, const float2& to );
    };
} // namespace sw
