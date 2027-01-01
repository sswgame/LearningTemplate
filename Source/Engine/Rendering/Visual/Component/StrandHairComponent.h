/**
 * @file StrandHairComponent.h
 * @brief 가닥 머리카락 컴포넌트입니다. 원점을 중심으로 한 머리 구에서 가닥이 자라고, 컴퓨트 시뮬레이션이 움직임을 풉니다(언리얼 Groom Component 와 같은 자리).
 * @details 카드 머리카락(`hair.hlsl`)과 같은 셰이딩(`hair_shading.hlsli`)을 씁니다. 색은 주 시점의 불투명 뒤에 그리고, 깊이 프리패스와 그림자 맵에도 그립니다(`StrandHairRenderer`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"
#include "Engine/Rendering/Visual/StrandHairShape.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "shared/scene/scene_compute_params.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 가닥을 밀어내는 몸 캡슐 하나입니다(월드). 구는 두 점이 같습니다. */
    struct StrandHairCapsule
    {
        float3  _start{};
        float3  _end{};
        float32 _radius{ 0.0f };
    };

    /** @brief 가닥 머리카락 하나의 그리기 · 시뮬레이션 값입니다(게임 스레드가 패킷에 싣고 렌더 스레드가 읽는다). */
    struct StrandHairDrawData
    {
        float4x4        _world{};
        StrandHairShape _shape{};
        /// @brief 그룸 에셋의 지금 판입니다. 있으면 쉬는 점은 여기서 오고 `_shape` 의 가닥 · 점 수는 에셋의 것이다.
        shared_ptr<const StrandGroomAsset> _pGroom{};
        float4                             _color{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 선형 RGB
        uint64                             _key{ 0 };                        ///< 컴포넌트 id. 렌더 쪽 GPU 상태를 프레임 사이에 잇는 키
        float32                            _width{ 0.004f };                 ///< 뿌리의 가닥 굵기(m). 끝으로 가며 가늘어진다
        float32                            _roughness{ 0.4f };
        float32                            _stiffness{ 0.1f };    ///< 쉬는 모양으로 당기는 비율(0..1, 60 Hz 한 걸음 기준)
        float32                            _damping{ 0.1f };      ///< 한 걸음에 잃는 속도 비율(0..1)
        float32                            _gravityScale{ 1.0f }; ///< 중력(9.81 m/s^2)에 곱하는 값
        float32                            _repulsion{ 0.05f };   ///< 가닥끼리 밀어내는 세기(0..1). 0 이면 끈다
        uint16                             _teleportSerial{ 0 };  ///< 바뀌면 시뮬레이션을 쉬는 모양에서 다시 시작한다
        uint32                             _capsuleCount{ 0 };    ///< `_arrCapsule` 의 쓰인 수
        /// @brief 몸 캡슐입니다. 컴포넌트가 아니라 패킷 수집(`StrandHairColliderUtil`)이 주인의 래그돌 바디에서 채운다.
        StrandHairCapsule _arrCapsule[SW_STRAND_HAIR_CAPSULE_CAPACITY]{};
    };

    /**
     * @class StrandHairComponent
     * @brief 가닥 머리카락 컴포넌트입니다. 컴포넌트 변환이 머리 구의 자리 · 방향 · 크기입니다.
     */
    REFLECT( Category = "Rendering 3D", DisplayName = "Strand Hair", Tooltip = "Simulates and draws individual hair strands rooted on a head sphere", Meta = "Icon=Cube" )
    class SW_API StrandHairComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( StrandHairComponent );

        explicit StrandHairComponent( GameObject& owner )
            : SceneComponent{ owner }
        {
        }
        ~StrandHairComponent() override = default;

        /** @brief 그리기 값을 채웁니다(게임 스레드 — 패킷 수집). 모양은 `StrandHairShape::sanitize` 를 거친다. */
        void writeDrawData( StrandHairDrawData& outData ) const;

    private:
        PROPERTY( Category = "Groom", DisplayName = "Groom Asset", Tooltip = "Imported strands (.groom); overrides the procedural strand count, point count, length, cap angle and droop" )
        AssetRef<StrandGroomAsset> _groom{};
        PROPERTY( Category = "Groom", DisplayName = "Strand Count", Min = 1, Tooltip = "Number of hair strands" )
        uint32 _strandCount{ 1024 };
        PROPERTY( Category = "Groom", DisplayName = "Points Per Strand", Min = 2, Max = 32, Tooltip = "Simulated points along one strand, root included" )
        uint32 _pointCount{ 8 };
        PROPERTY( Category = "Groom", DisplayName = "Length", Min = 0.001, Units = m, Tooltip = "Strand length" )
        float32 _length{ 0.3f };
        PROPERTY( Category = "Groom", DisplayName = "Root Radius", Min = 0.001, Units = m, Tooltip = "Radius of the head sphere the strands grow from and collide with", Meta = "Shape=None" )
        float32 _rootRadius{ 0.15f };
        PROPERTY( Category = "Groom", DisplayName = "Cap Angle", Min = 0.0, Max = 180.0, Tooltip = "How far from the top of the sphere the roots spread", Meta = "Shape=None" )
        Radians _capAngle{ Radians::fromDegrees( 70.0f ) };
        PROPERTY( Category = "Groom", DisplayName = "Droop", Min = 0.0, Tooltip = "How much the resting strands bend down from the surface normal" )
        float32 _droop{ 0.6f };
        PROPERTY( Category = "Appearance", DisplayName = "Color", Tooltip = "Hair color (alpha unused)" )
        SRGBColor _color{ 0.35f, 0.2f, 0.1f };
        PROPERTY( Category = "Appearance", DisplayName = "Width", Min = 0.0001, Units = m, Tooltip = "Strand width at the root; it tapers toward the tip" )
        float32 _width{ 0.004f };
        PROPERTY( Category = "Appearance", DisplayName = "Roughness", Min = 0.0, Max = 1.0, Tooltip = "Roughness of the hair highlight" )
        float32 _roughness{ 0.4f };
        PROPERTY( Category = "Simulation", DisplayName = "Stiffness", Min = 0.0, Max = 1.0, Tooltip = "How strongly strands return to their resting shape" )
        float32 _stiffness{ 0.1f };
        PROPERTY( Category = "Simulation", DisplayName = "Damping", Min = 0.0, Max = 1.0, Tooltip = "Fraction of velocity lost per simulation step" )
        float32 _damping{ 0.1f };
        PROPERTY( Category = "Simulation", DisplayName = "Gravity Scale", Min = 0.0, Tooltip = "Multiplier on gravity" )
        float32 _gravityScale{ 1.0f };
        PROPERTY( Category = "Simulation", DisplayName = "Strand Repulsion", Min = 0.0, Max = 1.0, Tooltip = "How strongly strands push out of crowded space (0 turns strand-to-strand collision off)" )
        float32 _repulsion{ 0.05f };

        // 그리기 값을 채울 때 경로가 바뀌면 다시 받는다. 받은 참조는 에셋이 다시 읽히면 새 판을 가리킨다.
        mutable SharedAssetRef<StrandGroomAsset> _groomAsset{};
        PROPERTY( NoSave )
        mutable string _groomAssetPath{};
    };
} // namespace sw
