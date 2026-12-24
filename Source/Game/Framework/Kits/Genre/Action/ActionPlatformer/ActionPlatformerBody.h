/**
 * @file ActionPlatformerBody.h
 * @brief 기반 `PlatformerMotor2D` 위에 얹는 이동 모드입니다. 우산 활공(검브렐라), 갈고리(갈고리 지점에 걸어 진자 운동을 하고 놓을 때 속도를 유지), 드릴(페퍼 그라인더에서 흙 칸 안을 파고 다니다 튀어나올 때 점프)을 다룹니다.
 * @details 흙과 갈고리 지점은 이 키트의 격자(`ActionTerrainGrid`)가 가진다. 흙은 기반 칸 지형에서는 벽(Solid)으로 칠해서 일반 몸은 그 위를 걷고, 드릴 모드만 그 안을 지나간다.
 *          일반 모드와 활공 모드는 기반 몸이 움직이고, 갈고리 모드와 드릴 모드는 이 몸이 직접 움직인 뒤 놓을 때 위치와 속도를 기반 몸에 돌려준다.
 *          고정 틱(권장 1/60)으로 호출하면 결정적이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Runtime/Character/Movement/PlatformerMotor2D.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /**
     * @class ActionTerrainGrid
     * @brief 키트의 칸 정보입니다. 흙(드릴로 파는 칸)과 갈고리 지점을 가집니다. 칸 크기와 원점은 기반 칸 지형과 같습니다.
     */
    REFLECT( DevOnly )
    class SW_KIT_API ActionTerrainGrid
    {
    public:
        REFLECT_BODY( DevOnly );

        ActionTerrainGrid();

        /**
         * @brief 글자로 칠합니다. 기반 `PlatformTileMap::loadFromDetachedText` 의 글자에 더해 'D' 는 흙(기반 지형에서는 벽), 'O' 는 갈고리 지점(칸 가운데이며, 기반 지형에서는 빈 칸)입니다.
         * @param outMap 기반 몸이 쓸 칸 지형(이 글로 함께 채운다)
         */
        [[nodiscard]] bool loadFromDetachedText( string_view text, float32 tileSize, const float2& origin, PlatformTileMap& outMap );

        bool isDirt( int32 x, int32 y ) const;
        bool isDirtAt( const float2& worldPosition ) const;
        /** @brief @p position 에서 가장 가까운 갈고리 지점(거리 [@p minDistance, @p maxDistance])의 인덱스를 반환합니다. 거리가 같으면 앞쪽 인덱스를 고르고, 없으면 비어 있습니다. */
        optional<int32> findGrapplePoint( const float2& position, float32 minDistance, float32 maxDistance ) const;

        const vector<float2>& getGrapplePoints() const { return _listGrapplePoint; }

    private:
        int32 computeTileX( float32 worldX ) const;
        int32 computeTileY( float32 worldY ) const;

    private:
        vector<uint8> _listDirt; ///< 칸마다 SW_TRUE 또는 SW_FALSE(`_topology` 의 칸 인덱스)
        PROPERTY( Transient )
        vector<float2> _listGrapplePoint;
        float2         _origin;
        float32        _tileSize;
        PROPERTY( Transient )
        GridTopology _topology;
    };
} // namespace sw

namespace sw
{
    /** @brief 이동 모드입니다. */
    ENUM()
    enum class ActionMoveMode : uint8
    {
        Normal = 0, ///< 기반 몸 그대로 움직인다
        Glide,      ///< 우산을 펴서 떨어지는 속도 상한과 중력이 줄어든다
        Grapple,    ///< 갈고리 진자 운동
        Drill,      ///< 흙 속 굴착
        WallRun     ///< 벽을 타고 달려 오른다
    };

    /** @brief 한 틱의 입력입니다. */
    struct ActionBodyInput
    {
        PlatformerInput _motor{};
        uint8           _bGlideHeld{ SW_FALSE };
        uint8           _bGrapplePressed{ SW_FALSE }; ///< 이번 틱에 눌렀다(가까운 지점에 건다)
        uint8           _bGrappleHeld{ SW_FALSE };    ///< 떼면 놓는다
        uint8           _bDrillHeld{ SW_FALSE };      ///< 누른 채 흙 쪽으로 가면 파고든다
    };
} // namespace sw

namespace sw
{
    /** @brief 한 틱에 일어난 일(비트)입니다. 기반 몸의 일은 `PlatformerMotor2D::hasEvent( PlatformerEvent::… )` 로 확인합니다. */
    struct ActionBodyEvent
    {
        static constexpr uint32 kGlideStarted    = 1u << 0;
        static constexpr uint32 kGlideEnded      = 1u << 1;
        static constexpr uint32 kGrappleAttached = 1u << 2;
        static constexpr uint32 kGrappleReleased = 1u << 3;
        static constexpr uint32 kDrillEntered    = 1u << 4;
        static constexpr uint32 kDrillExited     = 1u << 5;
        static constexpr uint32 kDrillJumped     = 1u << 6; ///< 튀어나오며 점프했다
        static constexpr uint32 kDrillAborted    = 1u << 7; ///< 흙에 닿지 못해 그만두었다
        static constexpr uint32 kWallRunStarted  = 1u << 8;
    };
} // namespace sw

namespace sw
{
    /**
     * @class ActionPlatformerBody
     * @brief 기반 몸 하나와 그 위의 이동 모드입니다.
     */
    REFLECT()
    class SW_KIT_API ActionPlatformerBody
    {
    public:
        REFLECT_BODY();

        ActionPlatformerBody();

        /** @brief 움직임 규칙(`<Motor>`)과 몸 설정(`<Body>`)을 @p catalog 에서만 받습니다(감사 K-4 — 기본 생성한 설정으로 몸을 열 길이 없다). */
        void initialize( const ActionPlatformerCatalog& catalog );
        void setPosition( const float2& position );
        void update( const PlatformTileMap& map, const ActionTerrainGrid& terrain, const ActionBodyInput& input, GameSeconds frameTime );

        ActionMoveMode getMode() const { return _mode; }
        float2         getPosition() const;
        float2         getVelocity() const;

        /**
         * @brief 이동 모드, 기반 몸(`PlatformerMotor2D`), 갈고리와 드릴의 위치, 속도, 밧줄 끝, 길이, 드릴 찾기 시간, 흙 안 표시를 씁니다.
         *        설정은 `initialize` 에서 받은 것이라 싣지 않습니다(활공이면 활공 설정을 다시 적용합니다). 지형은 `update` 의 인자이고, 이번 틱의 사건 비트도 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_REFLECTED_STATE_IO()
        /** @brief 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부릅니다. 기반 몸의 설정을 읽은 모드로 다시 걸고 사건 비트를 비운다. */
        void finishStateRead();

    private:
        static constexpr float32 kSurfaceProbeTile = 0.25f; ///< 벽 겉면을 찾는 걸음(타일 크기의 비율)

        /** @brief 기반 몸에 적용할 설정을 만듭니다. 활공이면 낙하 속도 상한과 중력을 줄인 설정입니다. */
        PlatformerSettings makeMotorSettings( bool bGlide ) const;
        void               setGlide( bool bGlide );
        /** @brief 활공 중이면 접습니다(다른 모드로 들어가기 전에 부른다). */
        void               leaveGlide();
        [[nodiscard]] bool tryAttachGrapple( const PlatformTileMap& map, const ActionTerrainGrid& terrain, float32 aimX );
        /** @brief 위쪽(가로 입력이 있으면 그쪽 비스듬히)으로 밧줄 길이 안의 첫 벽 타일 겉면입니다. 지도 밖 경계에는 걸지 않는다. */
        optional<float2>   findSurfaceAnchor( const PlatformTileMap& map, const float2& position, float32 aimX ) const;
        [[nodiscard]] bool tryEnterDrill( const ActionTerrainGrid& terrain, const ActionBodyInput& input );
        void               updateGrapple( const PlatformTileMap& map, const ActionBodyInput& input, float32 deltaTime );
        void               updateDrill( const PlatformTileMap& map, const ActionTerrainGrid& terrain, const ActionBodyInput& input, GameSeconds frameTime );
        /** @brief 흙에 닿기를 기다리는 시간을 흘리고, 다 되면 드릴을 그만둡니다. */
        void updateDrillSearch( GameSeconds frameTime );
        /** @brief 공중에서 벽 쪽을 누른 채 점프를 누르고 있고 점프의 오름이 다했으면 벽 달리기를 시작합니다. 한 번 뜬 동안 한 번이다. */
        void tryStartWallRun( const PlatformTileMap& map, const ActionBodyInput& input );
        /** @brief 벽 달리기 한 틱입니다. 손을 떼거나 · 시간이 다하거나 · 벽 끝을 넘으면 기반 몸으로 돌아갑니다. 점프를 다시 누르면 false 이며 부르는 쪽이 같은 틱에 벽 점프를 시킵니다. */
        [[nodiscard]] bool updateWallRun( const PlatformTileMap& map, const ActionBodyInput& input, GameSeconds frameTime );
        /** @brief 직접 움직이던 위치와 속도를 기반 몸에 돌려주고 일반 모드로 돌아갑니다. */
        void returnToMotor( const float2& velocity );

    private:
        PROPERTY( Transient )
        PlatformerSettings _motorSettings;
        PROPERTY( Transient )
        ActionBodyDef _settings;
        PROPERTY( RuntimeState )
        float2 _position{}; ///< 갈고리와 드릴 모드의 위치
        PROPERTY( RuntimeState )
        float2 _velocity{}; ///< 갈고리와 드릴 모드의 속도
        PROPERTY( RuntimeState )
        float2 _anchor{};
        PROPERTY( RuntimeState, Min = 0 )
        float32 _ropeLength{ 0.0f };
        PROPERTY( RuntimeState )
        Countdown _drillSearchTimer{};
        PROPERTY( RuntimeState )
        Countdown _wallRunTimer{};
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bWallRunSpent{ SW_FALSE }; ///< 이번에 뜬 동안 이미 벽을 달렸다(땅에 닿으면 풀린다)
        PROPERTY( Transient )
        uint32 _events; ///< 이번 틱의 `ActionBodyEvent` 비트. 테스트가 반사 칸으로 읽는다
        PROPERTY( RuntimeState )
        ActionMoveMode _mode{ ActionMoveMode::Normal };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bInsideDirt{ SW_FALSE };
        PROPERTY( RuntimeState )
        PlatformerMotor2D _motor{}; ///< 설정은 읽은 모드로 읽은 뒤 처리가 다시 건다(`finishStateRead`)
    };
} // namespace sw
