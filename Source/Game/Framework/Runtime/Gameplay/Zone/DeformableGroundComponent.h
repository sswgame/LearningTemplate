/**
 * @file DeformableGroundComponent.h
 * @brief 깊은 눈 · 모래 범위입니다. 지나간 자리를 파고 남은 깊이만큼 걷는 속도를 늦춥니다. 격자 규칙은 `GroundDeformationGrid.h` 에 있습니다.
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

#include "Game/Framework/Runtime/Gameplay/Zone/GroundDeformationGrid.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @class DeformableGroundComponent @brief 깊은 눈 · 모래 범위입니다. `GroundDeformationGrid.h` 머리말 참고. */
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
