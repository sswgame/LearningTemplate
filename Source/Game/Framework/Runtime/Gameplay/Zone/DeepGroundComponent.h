/**
 * @file DeepGroundComponent.h
 * @brief 깊은 눈 · 모래 — 상자 범위의 깊이를 월드에 고정된 CPU 격자로 들고, 지나간 자리를 파헤치며, 남은 깊이만큼 걷는 속도를 늦춥니다.
 * @details 게임플레이가 읽는 깊이의 정본은 이 격자다. 보이는 골은 `SurfaceDeformSubsystem` 도장(카메라를 따라가는 창, 전용 서버에는 없다)이고 판정에 읽지 않는다.
 *          범위(레벨 마스크)는 오브젝트의 로컬 XZ 상자 `_halfExtents` 다. 칸은 파인 깊이(cm)라 0 이 새 눈이고, `_refillSpeed` 로 다시 쌓인다(적설 · 모래 흘러내림).
 *          걷는 속도는 `CharacterControllerComponent::applyMoveScale`(여러 저항 중 가장 작은 값)로 넘긴다. 읽는 자리는 가는 쪽 몸 앞이라 자기가 낸 길에서는 덜 늦다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 파인 깊이(cm) 격자의 계산입니다. 칸 배열은 주인이 들고 상태에 싣습니다. 점은 범위 가운데가 원점인 로컬 m 입니다. */
    struct SW_GAME_API DeepGroundGrid
    {
        static constexpr float32 kStepsPerMeter = 100.0f; ///< 칸 깊이 한 단계 = 1 cm
        static constexpr float32 kMaxStepCount  = 255.0f; ///< 칸 한 바이트의 상한
        static constexpr float32 kMinCellSize   = 0.05f;

        uint32  _columnCount{ 0 };
        uint32  _rowCount{ 0 };
        float32 _cellSize{ 0.25f };

        /** @brief 점 (@p x, @p z) 의 칸 번호입니다. 범위 밖이면 `_columnCount * _rowCount` 입니다. */
        [[nodiscard]] uint32 findCell( float32 x, float32 z ) const;
        uint32               getCellCount() const { return _columnCount * _rowCount; }
        /** @brief 반지름 @p radius 안의 칸을 @p carveDepth (cm) 까지 팝니다(더 깊은 칸은 그대로). */
        void carve( vector<uint8>& inoutListCellDepth, float32 x, float32 z, float32 radius, uint8 carveDepth ) const;
        /** @brief 모든 칸을 @p amount (cm) 만큼 되메웁니다. */
        static void refill( vector<uint8>& inoutListCellDepth, uint8 amount );
        /** @brief 남은 깊이 @p remaining (m) 의 걷는 속도 계수입니다. 0 이면 1, @p fullDepth 이상이면 @p minScale. */
        [[nodiscard]] static float32 computeMoveScale( float32 remaining, float32 fullDepth, float32 minScale );
    };

    /** @class DeepGroundComponent @brief 깊은 눈 · 모래 범위입니다. 파일 머리말 참고. */
    REFLECT( Category = "Environment", DisplayName = "Deep Ground", Tooltip = "Deep snow or sand box: tagged characters dig a trench and are slowed by the depth left" )
    class SW_GAME_API DeepGroundComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DeepGroundComponent );

        /** @brief 한 변 칸 수의 상한입니다(상태 크기 = 칸 수 바이트). */
        static constexpr uint32 kMaxSideCellCount = 256;

        explicit DeepGroundComponent( GameObject& owner );
        ~DeepGroundComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 지금 파인 칸 수입니다(감시 값). */
        FUNCTION( Watch = "DeepGround.CarvedCellCount", Tooltip = "Cells of the first deep ground component that are dug now" )
        uint32 countCarvedCells() const;

        /** @brief 마지막 틱에 쓴 되메움 속도(m/s, 강설 몫 포함)입니다(감시 값). */
        FUNCTION( Watch = "DeepGround.RefillSpeed", Tooltip = "Refill speed of the first deep ground component, snowfall included" )
        float32 getCurrentRefillSpeed() const { return _currentRefillSpeed; }

        DeepGroundGrid makeGrid() const;

    private:
        /** @brief 대상마다 걷는 속도를 늦추고 지나간 칸을 팝니다(틱 뒤 게임 스레드). */
        void carveTargets( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Deep Ground", DisplayName = "Half Extents", Tooltip = "Half size of the box on the local XZ plane (y: height in which characters count)", Units = m )
        float3 _halfExtents{ 5.0f, 2.0f, 5.0f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Depth", Min = 0.0, Max = 2.5, Units = m )
        float32 _depth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Cell Size", Min = 0.05, Units = m )
        float32 _cellSize{ 0.25f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Body Radius", Min = 0.05, Tooltip = "Radius of the trench a body digs", Units = m )
        float32 _bodyRadius{ 0.35f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Carve Ratio", Min = 0.0, Max = 1.0, Tooltip = "Fraction of the depth a body digs out" )
        float32 _carveRatio{ 0.7f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Min Move Scale", Min = 0.0, Max = 1.0, Tooltip = "Walk speed factor in untouched ground of full slow depth" )
        float32 _minMoveScale{ 0.4f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Full Slow Depth", Min = 0.01, Tooltip = "Depth at which the slowdown is strongest", Units = m )
        float32 _fullSlowDepth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Refill Speed", Min = 0.0, Tooltip = "How fast trenches fill back (snowfall, sliding sand)", Units = "m/s" )
        float32 _refillSpeed{ 0.005f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Snowfall Refill Speed", Min = 0.0, Tooltip = "Extra refill speed at weather value snowfall = 1 (0 for sand)", Units = "m/s" )
        float32 _snowfallRefillSpeed{ 0.0f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Footprint", Tooltip = "Visual trench drawn on the surface under each body (empty: none)" )
        SurfaceStampDef _footprint{};
        PROPERTY( Category = "Deep Ground", DisplayName = "Target Tags", Required, Tooltip = "Objects with all of these tags and a character controller tread the ground" )
        TagContainer _targetTags{};

        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Cell Depth", Tooltip = "Runtime: dug depth per cell in centimetres" )
        vector<uint8> _listCellDepth;
        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Refill Carry", Tooltip = "Runtime: refill not yet applied", Units = m )
        float32 _refillCarry{ 0.0f };
        PROPERTY( Transient )
        float32 _pendingStep{ 0.0f };
        PROPERTY( Transient )
        float32 _currentRefillSpeed{ 0.0f };
    };
} // namespace sw
