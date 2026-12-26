/**
 * @file PlatformerMotor2D.h
 * @brief 2D 플랫포머 캐릭터 몸입니다. 타일 지형(벽, 한쪽 발판, 사다리) 위의 이동을 다룹니다.
 * @details 달리기, 점프(높이와 정점 시간으로 정의), 짧은 점프, 코요테 시간, 점프 미리 누르기, 다단 점프, 벽 미끄러짐, 벽 점프, 대시, 사다리,
 *          발판 아래로 내려가기, 45° 경사 땅을 지원합니다.
 *          메트로배니아, 액션 플랫포머, 2D 소울라이크가 같은 몸을 씁니다. 셀레스테와 할로우 나이트의 조작감을 내는 규칙들입니다. 좌표는 +X 오른쪽, +Y 위, 단위는 타일이 아니라 월드 단위입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Movement/InertiaSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ValidationContext;

    /** @brief 타일 종류입니다. */
    enum class PlatformTile : uint8
    {
        Empty = 0,
        Solid,
        OneWay, ///< 위에서만 밟힌다
        Ladder,
        Hazard,    ///< 닿으면 알린다(가시, 용암). 피해는 게임이 준다
        SlopeUp,   ///< 오른쪽으로 오르는 45° 땅(빗변 아래가 땅) — 상자 충돌에서는 비어 있고 발이 빗변에 붙는다
        SlopeDown, ///< 왼쪽으로 오르는 45° 땅
    };

    /** @brief 선분이 처음 들어선 벽 칸입니다(`PlatformTileMap::findSolidOnSegment`). */
    struct PlatformTileHit
    {
        float2 _position{}; ///< 벽 면 위의 자리
        float2 _normal{};   ///< 들어선 면의 바깥 법선. 벽 안에서 출발했으면 들어선 면이 없어 0 이다
    };

    /** @brief 타일 지형입니다. (0,0) 타일의 왼쪽 아래가 `_origin` 입니다. */
    class SW_GAME_API PlatformTileMap
    {
    public:
        /** @brief 타일 크기가 0 이하 · 유한하지 않거나, 칸 수가 음수 · 셀 수가 int32 를 넘거나, 원점이 유한하지 않으면 오류를 남기고 false 입니다(조용히 맞추지 않습니다). */
        [[nodiscard]] bool initialize( int32 width, int32 height, float32 tileSize, const float2& origin );
        void               setTile( int32 x, int32 y, PlatformTile tile );
        /** @brief 칸 여럿을 한 번에 칠합니다. 바뀐 칸이 있으면 토큰을 한 번만 새로 받는다(칸마다 `setTile` 이면 칸 수만큼 할당). */
        void setTiles( const vector<int2>& listCell, PlatformTile tile );
        void fillTiles( int32 minX, int32 minY, int32 maxX, int32 maxY, PlatformTile tile );
        /** @brief 글자로 칠합니다. 줄마다 한 행(첫 줄이 맨 위)이고, '#' 는 벽, '-' 는 한쪽 발판, 'H' 는 사다리, '^' 는 위험, '/' · '\' 는 오르막 · 내리막 경사, 나머지는 빈 타일입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view text, float32 tileSize, const float2& origin );

        /** @brief 맵 밖은 벽으로 봐서 떨어져 나가지 않게 합니다. 아래쪽 밖만 빈 타일(구덩이)입니다. */
        PlatformTile getTile( int32 x, int32 y ) const;
        /** @brief 선분 @p from → @p to 가 지나는 칸을 차례로 밟아 처음 만난 벽 칸입니다. 빠른 탄이 끝 칸만 보아 얇은 벽을 건너뛰지 않게 쓴다. */
        [[nodiscard]] optional<PlatformTileHit> findSolidOnSegment( const float2& from, const float2& to ) const;
        /**
         * @brief 중력 없이 바닥을 걷는 몸(반폭 @p halfWidth)이 @p position 에서 x 로 @p delta 만큼 걸은 뒤의 x 입니다. 벽 · 위험 칸 앞과 발판 끝에서는 걷지 않고 지금 x 를 답합니다.
         * @details 발밑에 바닥이 없는 몸(끌려와 떠 있는 적)은 발판 끝을 보지 않는다. 발판이 없어 영영 서 있지 않게 한다.
         */
        [[nodiscard]] float32 computeWalkX( const float2& position, float32 delta, float32 halfWidth ) const;
        int32                 computeTileX( float32 worldX ) const;
        int32                 computeTileY( float32 worldY ) const;
        float32               getTileLeft( int32 x ) const { return _origin._x + static_cast<float32>( x ) * _tileSize; }
        float32               getTileBottom( int32 y ) const { return _origin._y + static_cast<float32>( y ) * _tileSize; }
        float32               getTileSize() const { return _tileSize; }
        int32                 getWidth() const { return _topology._width; }
        int32                 getHeight() const { return _topology._height; }
        /** @brief 칸이 바뀔 때마다 새로 받는 토큰입니다. 칸에서 만든 보기 목록을 든 쪽이 토큰을 들고 견주어 다시 만들지 정한다(복사한 지도는 같은 칸이라 같은 토큰). */
        const IdentityToken& getRevision() const { return _revision; }

    private:
        /** @brief 칸만 쓰고 토큰은 건드리지 않습니다. 칸이 바뀌었으면 true 입니다. */
        bool writeTile( int32 x, int32 y, PlatformTile tile );

    private:
        vector<PlatformTile> _listTile{};
        IdentityToken        _revision{};
        float2               _origin{};
        float32              _tileSize{ 1.0f };
        GridTopology         _topology{}; ///< 타일 격자의 너비, 높이, 타일 번호
    };

    /**
     * @brief 움직임 수치입니다. 점프는 높이와 정점까지 시간으로 정합니다(중력 · 초속은 거기서 나온다).
     * @details 키트의 규칙 자산(액션 플랫포머 카탈로그의 `<Motor …/>`)이 읽는 칸은 모두 `Required` 다 — 데이터가 모든 칸을 적어야 하고 C++ 초기값은 데이터 길에 쓰이지 않는다(감사 K-4).
     *          초기값은 엔진 이동 부품의 기본 조율값으로 남긴다(언리얼 `UCharacterMovementComponent` · Godot `CharacterBody2D` 와 같은 자리 — 모터 단독 테스트가 쓴다).
     */
    REFLECT()
    struct SW_GAME_API PlatformerSettings
    {
        REFLECT_BODY();
        PROPERTY( Required )
        float2 _halfExtents{ 0.35f, 0.45f };
        PROPERTY( Required, Min = 0.0 )
        float32 _runSpeed{ 7.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _groundAcceleration{ 70.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _airAcceleration{ 40.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _jumpHeight{ 3.2f };
        PROPERTY( Required, Min = 0.001, Units = s )
        Duration _timeToApex{ Duration::fromSeconds( 0.38 ) }; ///< 중력 · 점프 초속을 이 값(초)으로 나눈다 — 0 은 받지 않는다
        PROPERTY( Required, Min = 0.0 )
        float32 _fallGravityScale{ 1.6f }; ///< 내려올 때 더 빨리(떠 있는 느낌을 줄인다)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _jumpCutRatio{ 0.45f }; ///< 오르는 중 점프를 떼면 위 속도를 이만큼으로(짧은 점프)
        PROPERTY( Required, Min = 0.0 )
        float32 _maxFallSpeed{ 18.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _coyoteTime{ Duration::fromMilliseconds( 100 ) };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _jumpBufferTime{ Duration::fromMilliseconds( 120 ) };
        PROPERTY( Required, Min = 0.0 )
        float32 _wallSlideSpeed{ 2.5f };
        PROPERTY( Required, Min = 0.0 )
        float32 _wallJumpSpeedX{ 7.5f };
        PROPERTY( Required, Min = 0.0 )
        float32 _wallJumpSpeedY{ 12.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _wallJumpLockTime{ Duration::fromMilliseconds( 150 ) }; ///< 벽 점프 직후 이 시간은 좌우 입력을 줄인다(같은 벽으로 바로 붙지 않게)
        PROPERTY( Required, Min = 0.0 )
        float32 _dashSpeed{ 18.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _dashDuration{ Duration::fromMilliseconds( 150 ) };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _dashCooldown{ Duration::fromMilliseconds( 300 ) };
        PROPERTY( Required, Min = 0.0 )
        float32 _climbSpeed{ 4.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _dropThroughTime{ Duration::fromMilliseconds( 250 ) };
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _dashEndSpeedScale{ 0.4f }; ///< 대시 끝에 남기는 속도 비율
        PROPERTY( Required, Min = 0.0 )
        float32 _climbJumpScale{ 0.8f }; ///< 사다리에서 뛸 때의 점프 속도 비율
        PROPERTY( Required, Min = 0.0 )
        float32 _climbSideScale{ 0.5f }; ///< 사다리에서 옆으로 움직이는 속도 비율(`_climbSpeed` 에 곱한다)
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _moveDeadzone{ 0.1f }; ///< 좌우 입력이 이보다 커야 바라보는 쪽 · 벽 붙기가 바뀐다
        PROPERTY( Required, Min = 0 )
        int32 _extraJumpCount{ 0 }; ///< 공중 점프 수(2단 점프 = 1)
        PROPERTY( Required, Min = 0 )
        int32 _airDashCount{ 1 };
        PROPERTY( Required )
        bool _bWallJump{ true };
        /**
         * @brief 경사 땅의 관성(탈것 · 썰매와 같은 식 `InertiaSettings::computeAlongAcceleration`)입니다. 기본은 경사가 당기지 않는다(`_slopeScale` 0 —
         *        메가맨 · 메트로이드처럼 경사에서 미끄러지지 않는다). 썰매 같은 미끄럼은 `_slopeScale` 을 올리고 `_groundAcceleration` 을 낮춘다.
         */
        InertiaSettings _slopeInertia{ makeNoSlopePull() };

        /** @brief 경사가 당기지 않는 관성 수치입니다(나머지 칸은 `InertiaSettings` 기본). */
        static InertiaSettings makeNoSlopePull()
        {
            InertiaSettings inertia;
            inertia._slopeScale = 0.0f;
            return inertia;
        }
    };

    /** @brief 한 틱의 입력입니다. */
    struct PlatformerInput
    {
        float2 _move{};                   ///< -1..1
        uint8  _bJumpPressed{ SW_FALSE }; ///< 이번 틱에 눌렀다
        uint8  _bJumpHeld{ SW_FALSE };
        uint8  _bDashPressed{ SW_FALSE };
    };

    /** @brief 한 틱에 일어난 일(비트)입니다. */
    struct PlatformerEvent
    {
        static constexpr uint32 kJumped        = 1u << 0;
        static constexpr uint32 kAirJumped     = 1u << 1;
        static constexpr uint32 kWallJumped    = 1u << 2;
        static constexpr uint32 kLanded        = 1u << 3;
        static constexpr uint32 kDashed        = 1u << 4;
        static constexpr uint32 kHitCeiling    = 1u << 5;
        static constexpr uint32 kTouchedHazard = 1u << 6;
    };

    /**
     * @class PlatformerMotor2D
     * @brief 고정 틱(권장 1/60)으로 부릅니다. 겹침은 축마다 따로 해소해(X 다음 Y) 모서리에 걸리지 않게 하고, 한 틱 이동이 타일 반보다 크면 나눠 움직입니다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API PlatformerMotor2D
    {
    public:
        REFLECT_BODY();

        PlatformerMotor2D();

        void setSettings( const PlatformerSettings& settings );
        /** @brief 수치만 바꿉니다. 남은 공중 점프 · 대시는 그대로 두고 새 상한 위로만 줄입니다 — 활공처럼 공중에서 켜고 끄는 조정이 횟수를 채우면 무한 공중 점프가 된다. */
        void changeTuning( const PlatformerSettings& settings );
        void setPosition( const float2& position );
        void setVelocity( const float2& velocity ) { _velocity = velocity; }
        /** @brief 넉백이나 튕기기입니다. 속도를 더하고 대시를 끊습니다. */
        void addImpulse( const float2& impulse );
        void update( const PlatformTileMap& map, const PlatformerInput& input, GameSeconds frameTime );

        const float2& getPosition() const { return _position; }
        const float2& getVelocity() const { return _velocity; }
        bool          isGrounded() const { return _bGrounded != SW_FALSE; }
        bool          isClimbing() const { return _bClimbing != SW_FALSE; }
        /** @brief 벽 미끄러짐 중에 붙은 벽 쪽입니다. -1 은 왼쪽, 1 은 오른쪽, 0 은 없음입니다. */
        int32                     getWallSide() const { return _wallSide; }
        int32                     getFacing() const { return _facing; }
        bool                      hasEvent( uint32 event ) const { return ( _events & event ) != 0; }
        float32                   getGravity() const;
        float32                   getJumpSpeed() const;
        const PlatformerSettings& getSettings() const { return _settings; }

        /**
         * @brief 위치, 속도, 타이머, 남은 점프, 대시, 벽, 방향, 바닥, 사다리 오르기, 상승을 씁니다(리플렉션 상태 칸). 설정과 이번 스텝의 사건 비트는 싣지 않습니다.
         *        `writeState` 의 바이트로 바꿉니다. 깨졌으면 false 이고 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 이번 스텝의 사건 비트를 비웁니다. 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부르므로 모터를 칸으로 든 형식의 읽기도 비운다. */
        void clearEvents() { _events = 0; }
        /** @brief 읽기 검사입니다(바라보는 쪽은 -1 · 1 둘뿐 — 0 이면 입력 없는 대시 방향이 영 벡터라 정규화가 NaN 을 낸다). 모터를 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        bool isBlocked( const PlatformTileMap& map, const float2& center, bool bFromAbove, float32 previousBottom ) const;
        bool isTouching( const PlatformTileMap& map, PlatformTile tile ) const;
        /**
         * @brief 몸 아래(왼쪽 끝 · 가운데 · 오른쪽 끝)의 가장 높은 경사 빗변을 찾습니다. 발이 빗변보다 @p snapUp 아래 · @p snapDown 위 사이면 빗변 높이와 오르는 쪽(+1 오른쪽, -1 왼쪽)을 냅니다.
         * @details 경사 칸은 상자 충돌(`isBlocked`)에서 비어 있다 — 걸으며 빗변에 파고든 만큼 올리고(오르막), 서 있던 몸은 빗변을 따라 내린다(내리막에서 뜨지 않게).
         */
        bool tryGetSlopeSurface( const PlatformTileMap& map, float32 snapUp, float32 snapDown, float32& outSurfaceY, int32& outRise ) const;
        void moveAxis( const PlatformTileMap& map, float32 delta, bool bVertical );
        void startJump( float32 speed, uint32 event );
        /** @brief 대시를 누르고 쓸 수 있으면 입력 방향으로 대시를 시작합니다. 입력이 없으면 바라보는 쪽입니다. 대시는 중력 없이 곧게 갑니다. */
        void tryStartDash( const PlatformerInput& input, float32 moveX, float32 moveY, bool bWasGrounded );
        /** @brief 걷기와 공중 상태의 한 틱입니다. 좌우 가속, 벽 미끄러짐, 점프, 짧은 점프, 중력을 차례로 적용합니다. */
        void updateRunAndJump( const PlatformTileMap& map, const PlatformerInput& input, float32 moveX, bool bWasGrounded, float32 deltaTime );
        /** @brief 버퍼된 점프를 땅(코요테 포함), 벽, 공중 점프 순으로 시도합니다. @p bWallLeft 와 @p bWallRight 는 양옆 벽이 막혔는지입니다. */
        void tryJump( bool bWallLeft, bool bWallRight );

    private:
        PROPERTY( Transient )
        PlatformerSettings _settings;
        PROPERTY( RuntimeState )
        float2 _position{};
        PROPERTY( RuntimeState )
        float2 _velocity{};
        PROPERTY( RuntimeState )
        Countdown _coyote{};
        PROPERTY( RuntimeState )
        Countdown _jumpBuffer{};
        PROPERTY( RuntimeState )
        Countdown _wallLock{};
        PROPERTY( RuntimeState )
        Countdown _dash{};
        PROPERTY( RuntimeState )
        Countdown _dashCooldown{};
        PROPERTY( RuntimeState )
        Countdown _dropThrough{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _extraJumpsLeft{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _airDashesLeft{ 0 };
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        int32 _wallSide{ 0 }; ///< -1 왼쪽 · 0 없음 · 1 오른쪽(벽 점프 가로 속도에 곱한다)
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        int32 _facing{ 1 }; ///< -1 · 1(0 은 `validateRead` 가 거절한다)
        PROPERTY( Transient )
        uint32 _events;
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bGrounded{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bClimbing{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bRising{ SW_FALSE }; ///< 점프로 오르는 중(짧은 점프 판정)
    };
} // namespace sw
