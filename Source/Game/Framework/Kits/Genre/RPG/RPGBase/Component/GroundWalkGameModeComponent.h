/**
 * @file GroundWalkGameModeComponent.h
 * @brief 캐릭터 몸 없이 땅 위의 자리 하나를 걷게 하는 RPG 디렉터의 베이스입니다(JRPG · 몬스터 수집 · 몬스터 사냥).
 * @details 걷는 설정 · 시작 자리 · 지금 자리 · 입력 축 · 카메라 초점을 쥔다. 파생은 걷는 단계인지(`isWalkPhase`)만 답하고 걸음을 부른다(`walk`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Base/WorldOrigin.h"

#include "Game/Framework/Kits/Genre/RPG/RPGBase/GroundWalkSettings.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GroundWalkGameModeComponent
     * @brief 플레이어의 땅 자리와 걸음을 쥔 판 디렉터입니다.
     */
    REFLECT( Abstract, Category = "RPG", DisplayName = "Ground Walk Game Mode", Tooltip = "Base of the game modes whose player is a point walking on the ground plane" )
    class SW_KIT_BASE_API GroundWalkGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        ~GroundWalkGameModeComponent() override;

        /** @brief 걷는 축을 넘깁니다. 다음 걸음이 쓰고 마지막 값으로 덮습니다. 도는 판의 걷는 단계(`isWalkPhase`)가 아니면 받지 않고 false 입니다. */
        [[nodiscard]] bool submitMove( float2 move );

        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        FUNCTION( Watch = "GroundWalk.PlayerX", Tooltip = "Absolute ground-plane X (m) of the player" )
        float32 getPlayerX() const { return _playerPosition._x; }

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

    protected:
        explicit GroundWalkGameModeComponent( GameObject& owner );

        /** @brief 지금 단계에서 걸을 수 있으면 true 입니다. 판이 도는지는 `submitMove` 가 본다. */
        virtual bool isWalkPhase() const = 0;
        /** @brief 지금 걷는 설정입니다. 걷는 네모가 장소마다 다른 디렉터만 덮는다. */
        virtual GroundWalkSettings makeWalkSettings() const { return _walkSettings; }
        /** @brief 카메라가 볼 자리입니다. 걷지 않는 화면(세계 지도)이 있는 디렉터만 덮는다. */
        virtual AbsolutePosition findCameraFocus() const { return getPlayerPosition(); }

        const float2& getStartPosition() const { return _startPosition; }
        const float2& getGroundPosition() const { return _playerPosition; }
        /** @brief 플레이어를 @p ground 에 세우고 걸음을 멈춥니다. */
        void placePlayer( const float2& ground );
        void stopWalk() { _commandMove = float2{ 0.0f, 0.0f }; }
        /** @brief 마지막 입력 축으로 @p deltaTime 초 걷습니다. @return 간 거리(m)입니다. */
        float32 walk( float32 deltaTime );
        /** @brief 지금 자리가 걷는 네모 안이면 true 입니다. 상태를 읽은 파생이 네모 밖 · NaN 자리를 거절할 때 쓴다. */
        [[nodiscard]] bool isInWalkBox() const;

    private:
        PROPERTY( Category = "Field", DisplayName = "Start", Tooltip = "Absolute ground-plane position (X, Z) the player starts at" )
        float2 _startPosition{ 0.0f, 0.0f };
        PROPERTY( Required, Category = "Field", DisplayName = "Walk", Tooltip = "Speed, body radius and the ground-plane box the player can walk in" )
        GroundWalkSettings _walkSettings{};
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( Transient )
        float2 _commandMove{ 0.0f, 0.0f }; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<GroundWalkGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
