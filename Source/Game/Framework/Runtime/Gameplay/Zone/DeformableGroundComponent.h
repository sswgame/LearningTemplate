/**
 * @file DeformableGroundComponent.h
 * @brief 깊은 눈 · 모래 범위입니다. 지나간 자리를 파고 남은 깊이만큼 걷는 속도를 늦춥니다. 격자 규칙은 `GroundDeformationGrid` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct VFXEffectDef;

    /**
     * @brief 파인 깊이(cm) 격자의 계산입니다. 칸 배열은 주인이 들고 상태에 싣습니다. 점은 범위 가운데가 원점인 로컬 m 입니다.
     * @details 깊은 눈 · 모래 — 상자 범위(레벨 마스크, 오브젝트의 로컬 XZ 상자 `_halfExtents`)의 깊이를 월드에 고정된 CPU 격자로 들고, 지나간 자리를 파헤치며, 남은 깊이만큼 걷는
     *          속도를 늦춘다. 게임플레이가 읽는 깊이의 정본은 이 격자다. 보이는 골은 `SurfaceDeformSubsystem` 도장(카메라를 따라가는 창, 전용 서버에는 없다)이고 판정에 읽지 않는다.
     *          칸은 파인 깊이라 0 이 새 눈이고, `_refillSpeed` 로 다시 쌓인다(적설 · 모래 흘러내림). 걷는 속도는 `CharacterControllerComponent::applyMoveScale`(여러 저항 중 가장 작은 값)로
     *          넘긴다. 읽는 자리는 가는 쪽 몸 앞이라 자기가 낸 길에서는 덜 늦다.
     */
    struct SW_GAME_API GroundDeformationGrid
    {
        static constexpr float32 kStepsPerMeter = 100.0f; ///< 칸 깊이 한 단계 = 1 cm
        static constexpr float32 kMaxStepCount  = 255.0f; ///< 칸 한 바이트의 상한
        static constexpr float32 kMinCellSize   = 0.05f;

        uint32  _columnCount{ 0 };
        uint32  _rowCount{ 0 };
        float32 _cellSize{ 0.25f };

        /** @brief 반 크기(@p halfX, @p halfZ) 상자를 덮는 격자입니다. 한 변이 @p maxSide 칸을 넘으면 칸을 키워 상자 전체를 덮습니다. */
        [[nodiscard]] static GroundDeformationGrid make( float32 halfX, float32 halfZ, float32 cellSize, uint32 maxSide );
        /** @brief 되메움 잔량에 @p added (m) 를 더하고, 이번에 메울 칸 단계 수를 뺍니다. 잔량은 칸 상한에서 멈춰 오래 비운 뒤의 남는 몫이 새 자국을 지우지 않습니다. */
        [[nodiscard]] static uint8 takeRefillSteps( float32& inoutCarry, float32 added );
        /** @brief 점 (@p x, @p z) 의 칸 번호입니다. 범위 밖이면 `_columnCount * _rowCount` 입니다. */
        [[nodiscard]] uint32 findCell( float32 x, float32 z ) const;
        uint32               getCellCount() const { return _columnCount * _rowCount; }
        /** @brief 반지름 @p radius 안의 칸을 @p carveDepth (cm) 까지 팝니다(더 깊은 칸은 그대로). 덜 파였던(절반 미만) 칸을 판 수를 돌려줍니다 — 새 눈을 헤칠 때만 가루가 인다. */
        uint32 carve( vector<uint8>& inoutListCellDepth, float32 x, float32 z, float32 radius, uint8 carveDepth ) const;
        /** @brief 모든 칸을 @p amount (cm) 만큼 되메웁니다. */
        static void refill( vector<uint8>& inoutListCellDepth, uint8 amount );
        /** @brief 남은 깊이 @p remaining (m) 의 걷는 속도 계수입니다. 0 이면 1, @p fullDepth 이상이면 @p minScale. */
        [[nodiscard]] static float32 computeMoveScale( float32 remaining, float32 fullDepth, float32 minScale );
    };

    /** @class DeformableGroundComponent @brief 깊은 눈 · 모래 범위입니다. `GroundDeformationGrid` 참고. */
    REFLECT( Category = "Environment", DisplayName = "Deep Ground", Tooltip = "Deep snow or sand box: tagged characters dig a trench and are slowed by the depth left" )
    class SW_GAME_API DeformableGroundComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DeformableGroundComponent );

        /** @brief 한 변 칸 수의 상한입니다(상태 크기 = 칸 수 바이트). */
        static constexpr uint32 kMaxSideCellCount = 256;

        explicit DeformableGroundComponent( GameObject& owner );
        ~DeformableGroundComponent() override = default;

        void onTick( TickContext& context ) override;
        /** @brief 내려가 있던 시간만큼 다음 틱이 되메웁니다. */
        void catchUpTime( GameSeconds away ) { _pendingStep += away.count(); }
        /** @brief 마지막 틱에 쓴 되메움 속도(m/s, 강설 몫 포함)입니다. */
        float32 getCurrentRefillSpeed() const { return _currentRefillSpeed; }

    private:
        /** @brief 대상마다 걷는 속도를 늦추고 지나간 칸을 팝니다(틱 뒤 게임 스레드). */
        void                  carveTargets( GameObjectManager& manager );
        GroundDeformationGrid makeGrid() const;

    private:
        PROPERTY( Category = "Deep Ground", DisplayName = "Half Extents", Tooltip = "Half size of the box on the local XZ plane (y: height in which characters count)", Units = m, Meta = "Shape=Box, ShapeScale=Transform" )
        float3 _halfExtents{ 5.0f, 2.0f, 5.0f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Depth", Min = 0.0, Max = 2.5, Units = m )
        float32 _depth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Cell Size", Min = 0.05, Units = m )
        float32 _cellSize{ 0.25f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Body Radius", Min = 0.05, Tooltip = "Radius of the trench a body digs", Units = m, Meta = "Shape=None" )
        float32 _bodyRadius{ 0.35f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Carve Ratio", Min = 0.0, Max = 1.0, Tooltip = "Fraction of the depth a body digs out" )
        float32 _carveRatio{ 0.7f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Min Move Scale", Min = 0.0, Max = 1.0, Tooltip = "Walk speed factor in untouched ground of full slow depth" )
        float32 _minMoveScale{ 0.4f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Full Slow Depth", Min = 0.01, Tooltip = "Depth at which the slowdown is strongest", Units = m )
        float32 _fullSlowDepth{ 0.5f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Refill Speed", Min = 0.0, Tooltip = "How fast trenches fill back (snowfall, sliding sand)", Units = "m/s" )
        float32 _refillSpeed{ 0.005f };
        PROPERTY( Category = "Deep Ground", DisplayName = "Snowfall Refill Speed", Min = 0.0, Tooltip = "Extra refill speed when the snow value is 1 (0 for sand)", Units = "m/s" )
        float32 _snowfallRefillSpeed{ 0.0f };
        PROPERTY( DefaultName, Category = "Deep Ground", DisplayName = "Snow Value", Tooltip = "Weather value read as snowfall strength (WeatherCatalog <Values>)" )
        hashed_string _snowValue{ "snowfall" };
        PROPERTY( Category = "Deep Ground", DisplayName = "Footprint", Tooltip = "Visual trench drawn on the surface under each body (empty: none)" )
        SurfaceStampDef _footprint{};
        PROPERTY( Category = "Deep Ground", DisplayName = "Target Tags", Required, Tooltip = "Objects with all of these tags and a character controller or a rigged body tread the ground" )
        TagContainer _targetTags{};
        PROPERTY( Category = "Deep Ground", DisplayName = "Burst Effect", Tooltip = "One-shot powder effect where a body breaks fresh snow or sand; empty for none" )
        AssetRef<VFXEffectDef> _burstEffect;
        PROPERTY( Category = "Deep Ground", DisplayName = "Burst Pool Size", Min = 1, Max = 64, Tooltip = "Copies of the burst that play at once; the oldest restarts when all play" )
        uint32 _burstPoolSize{ 8 };
        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<DeformableGroundComponent> _catchUpPort{ *this };

        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Cell Depth", Tooltip = "Runtime: dug depth per cell in centimetres" )
        vector<uint8> _listCellDepth;
        PROPERTY( RuntimeState, Category = "Deep Ground", DisplayName = "Refill Carry", Tooltip = "Runtime: refill not yet applied", Units = m )
        float32 _refillCarry{ 0.0f };
        PROPERTY( NoSave )
        float32 _pendingStep{ 0.0f };
        PROPERTY( NoSave )
        vector<GameObject*> _listTagged; ///< 틱마다 태그 색인의 답을 받는 버퍼(용량 재사용)
        PROPERTY( NoSave )
        float32 _currentRefillSpeed{ 0.0f }; ///< 마지막 틱에 쓴 되메움 속도(m/s, 강설 몫 포함)
        PROPERTY( NoSave, ReadOnly, Watch = "DeepGround.FootSink", Tooltip = "Pressed depth under the feet of the deepest target of the first deep ground component, in metres" )
        float32 _currentFootSink{ 0.0f }; ///< 마지막 틱에 대상 발밑에 건 눌린 깊이(m, 가장 깊은 대상)
    };
} // namespace sw
