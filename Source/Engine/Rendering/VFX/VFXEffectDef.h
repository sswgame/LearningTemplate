/**
 * @file VFXEffectDef.h
 * @brief 파티클 효과의 데이터(`*.vfx.xml`)입니다. 효과 하나가 방출기 목록을 갖고, 방출기 하나가 입자 한 종류의 방출 · 수명 · 모양을 적습니다.
 * @details 시뮬레이션이 CPU(`VFXCPUSimulation`)든 GPU든 같은 형식을 읽습니다(렌더 입력 형식 `GPUParticle` 도 하나).
 *          유니티 ParticleSystem 의 모듈, 언리얼 Niagara 의 방출기에 해당하는 고정 모듈 묶음입니다. 다형 목록과 그래프는 두지 않습니다.
 *
 *          파일은 리플렉션 구조체로 읽는다(`ReflectedXMLFile` — 모르는 이름 · 읽지 못한 값 · 범위 밖 값은 오류). 필수 칸의 기본값은 틀린 값
 *          (비어 있거나 0)이라 파일에서 빠지면 `validate` 가 로드를 실패시킨다. 코드에 내장 효과나 기본 텍스처가 없다.
 *          좌표는 시뮬레이션 공간이고, 커브의 시간은 입자 수명의 비율(0..1)이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Rendering/VFX/GPUParticle.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Material;
    struct MeshAssetFormat;
    class Texture2D;

    /** @brief 입자를 그릴 때 색을 섞는 방식입니다. 방출기 하나가 투명 정렬 후보 하나이므로 방출기마다 하나입니다. */
    ENUM()
    enum class VFXBlendMode : uint8
    {
        Alpha,    ///< SrcAlpha / InvSourceAlpha
        Additive, ///< SrcAlpha / One — 불꽃 · 빛줄기
    };

    /** @brief 방출기의 입자를 그리는 모양입니다(Niagara 의 렌더러 · 유니티 ParticleSystemRenderer 의 Render Mode). */
    ENUM()
    enum class VFXRenderMode : uint8
    {
        Billboard, ///< 카메라를 보는 사각형 하나(`particle.hlsl`)
        Ribbon,    ///< 태어난 순서로 이웃 입자를 잇는 띠: 꼬리 · 칼 궤적(`particle.hlsl` 의 띠 경로). 텍스처 u 는 길이(수명 비율), v 는 폭이다(언리얼 · 유니티 띠와 같다). 세로로 그린 줄 텍스처(Kenney `trace_*`)는 한 열만 읽혀 보이지 않는다
        Mesh,      ///< 입자마다 메시 하나(`_mesh` — 메시 인스턴스 배치로 메시 경로를 그대로 탄다)
    };

    /** @brief 입자가 사는 공간입니다(유니티 Simulation Space · 언리얼 Niagara Local Space). */
    ENUM()
    enum class VFXSimulationSpace : uint8
    {
        Local, ///< 방출기를 따라 움직인다
        World, ///< 태어난 월드 자리에 남는다 — 카메라를 따라가는 비 · 눈이 끌려가지 않는다. 방출기의 이동 · 회전은 태어나는 자리와 속도에만 들고 중력은 월드 축이다. 배율은 재생 시작의 것이다
    };

    /** @brief 입자가 무엇에 닿았을 때 반응하는지입니다. */
    ENUM()
    enum class VFXCollisionMode : uint8
    {
        None,   ///< 닿음을 보지 않는다
        Bounce, ///< 닿은 면에서 튄다(`_restitution` · `_friction`)
        Kill,   ///< 닿으면 사라진다
    };

    /**
     * @brief 충돌을 무엇으로 찾는지입니다. 방법이 시뮬레이션 대상을 정한다(언리얼 Niagara 의 CPU 레이 트레이스 · GPU 깊이 버퍼 충돌).
     */
    ENUM()
    enum class VFXCollisionMethod : uint8
    {
        PhysicsRaycast, ///< 물리 씬(3D)에 한 단계의 선분을 쏜다 — CPU 전용(게임 스레드의 물리 씬)
        SceneDepth,     ///< 주 시점의 지난 프레임 깊이와 비교한다 — GPU 전용. 화면 밖 · 가려진 면은 못 본다(`VFXCollisionDef` 설명)
        RainOcclusion,  ///< 위에서 내려다본 비 가림 맵(`RainOcclusionComponent`)과 비교한다 — GPU 전용, 없애기(Kill)만. 맵이 덮는 범위의 지붕 아래면 화면 밖이어도 사라진다
    };

    /** @brief 입자가 태어나는 모양입니다(언리얼 Niagara Shape Location, 유니티 Shape 모듈, Godot emission shape). 값은 vfx_simulate.hlsli 의 SW_VFX_SPAWN_SHAPE_* 와 같다. */
    ENUM()
    enum class VFXSpawnShape : uint8
    {
        Box,    ///< 반 크기 `_halfExtents` 의 상자(모두 0 이면 방출기 점)
        Sphere, ///< 반지름 `_radius` 의 구
        Cone,   ///< 꼭짓점이 방출기이고 +Y 로 열린 원뿔(반각 `_coneAngle`, 길이 `_radius`)
        Circle, ///< XZ 평면의 원판(반지름 `_radius`)
    };

    /**
     * @struct VFXSimulationTargetSet
     * @brief 방출기를 시뮬레이션하는 곳(`ProcessorType`, 언리얼 Niagara 방출기의 Sim Target)의 집합입니다. 모듈마다 자기가 돌 수 있는 곳을 이 값으로 선언하고, 방출기는 교집합을 씁니다.
     * @details 방출기 데이터의 칸이 아니다. 고를 수 있는 것은 모듈이 정하므로 칸을 두면 틀린 조합만 하나 더 생긴다. 둘 다 되는 방출기는 GPU 다(`VFXComponent`).
     *          `CPU` 는 `VFXCPUSimulation`(게임 스레드가 입자 배열을 낸다), `GPU` 는 vfx_simulate.hlsl(렌더 스레드가 컴퓨트로 돌리고 간접 인자로 그린다, `VFXGPUSimulation`)이다. 두 곳은 같은 형식(`GPUParticle`)을 낸다.
     */
    struct VFXSimulationTargetSet
    {
        uint8 _bits{ 0 };

        /** @brief CPU 와 GPU 둘 다입니다. */
        static constexpr VFXSimulationTargetSet makeAll() { return VFXSimulationTargetSet{ static_cast<uint8>( makeBit( ProcessorType::CPU ) | makeBit( ProcessorType::GPU ) ) }; }
        /** @brief @p target 하나뿐입니다. */
        static constexpr VFXSimulationTargetSet makeOnly( ProcessorType target ) { return VFXSimulationTargetSet{ makeBit( target ) }; }

        /** @brief @p target 이 들어 있으면 true 입니다. */
        constexpr bool has( ProcessorType target ) const { return ( _bits & makeBit( target ) ) != 0; }
        /** @brief 비었으면(어느 곳에서도 돌 수 없으면) true 입니다. */
        constexpr bool isEmpty() const { return _bits == 0; }
        /** @brief 두 집합의 교집합입니다. */
        constexpr VFXSimulationTargetSet intersect( VFXSimulationTargetSet other ) const { return VFXSimulationTargetSet{ static_cast<uint8>( _bits & other._bits ) }; }

    private:
        static constexpr uint8 makeBit( ProcessorType target ) { return EnumUtil::bit<uint8>( target ); }
    };

    /** @brief 메시 입자(`VFXRenderMode::Mesh`)의 메시와 머티리얼입니다. */
    REFLECT()
    struct SW_API VFXMeshRenderDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Mesh asset path or built-in shape id of each particle (required for Mesh render mode)" )
        AssetRef<MeshAssetFormat> _meshID;
        PROPERTY( Tooltip = "Material of the particle meshes; empty uses the scene default" )
        AssetRef<Material> _materialPath;

        /** @brief 칸의 기본값으로 만듭니다. .cpp 에 두는 까닭은 `VFXEmitterDef()` 와 같다(`Material.h` · `MeshAssetFormat.h` 를 .cpp 만 읽는다). */
        VFXMeshRenderDef();

        /**
         * @brief 메시 입자는 CPU · GPU 둘 다 돈다. GPU 는 배치의 인스턴스 구간에 행렬을 쓰고 컬링이 간접 인자를 만든다(`VFXGPUSimulation`).
         * @details 머티리얼의 블렌드는 머티리얼을 읽어야 알 수 있어 여기서 가르지 않는다 — GPU 메시는 불투명 머티리얼만 받고, 투명이면
         *          컴포넌트가 오류로 그리지 않는다(`VFXComponent` 의 `isGPUMeshBlendSupported` — 투명 정렬은 CPU 행렬로 한다).
         */
        VFXSimulationTargetSet getSupportedTargets() const { return VFXSimulationTargetSet::makeAll(); }
    };

    /**
     * @brief 입자 충돌입니다. 방법(`_method`)이 시뮬레이션 대상을 정합니다.
     * @details `PhysicsRaycast`(CPU): 한 단계에 움직인 선분을 물리 씬(3D)에 쏘아 처음 닿은 면에서 반응한다(언리얼 Niagara 의 CPU 레이 트레이스 충돌).
     *          좌표는 시뮬레이션 공간이고 월드 변환은 부르는 쪽이 한다(`IVFXCollisionScene`).
     *          `SceneDepth`(GPU): 입자를 주 시점의 지난 프레임 깊이(`FrameRenderer` 의 깊이 히스토리)에 투영해, 깊이 면 뒤로 `_depthThickness` 안쪽에
     *          들어가면 닿은 것으로 본다. 법선은 깊이의 이웃 텍셀 기울기다(언리얼 Niagara GPU 깊이 버퍼 충돌). 한계: 화면 밖과 가려진 면(다른 물체 뒤)은
     *          보지 못하고, 깊이 두께보다 빨리 지나가면 뚫고, 한 프레임 늦은 깊이라 빠르게 움직이는 면은 어긋난다. 추가 뷰의 깊이는 쓰지 않는다.
     *          `RainOcclusion`(GPU): 지난 프레임의 비 가림 맵(위에서 내려다본 깊이)보다 아래면 사라진다 — 많은 빗방울을 물리 광선 없이 실내에서 뺀다(Godot GPUParticles 의 높이 맵 충돌).
     *          씬에 맵이 없거나 품질(`RenderSettings::_rainOcclusionResolution` 0 — 모바일)이 껐으면 가려지지 않는다.
     *          모든 방법이 입자 크기는 보지 않는다(점 충돌).
     */
    REFLECT()
    struct SW_API VFXCollisionDef
    {
        REFLECT_BODY();

        /** @brief 튄 입자를 닿은 면에서 띄우는 거리(미터)입니다. 다음 단계가 같은 면에서 시작해 다시 닿지 않게 한다. CPU · GPU 충돌이 같은 값을 쓴다(GPU 는 매개변수로 받는다). */
        static constexpr float32 kSurfaceSkin = 0.001f;

        PROPERTY( Tooltip = "What a particle does when it hits something" )
        VFXCollisionMode _mode{ VFXCollisionMode::None };
        PROPERTY( Tooltip = "How hits are found: PhysicsRaycast (CPU simulation), SceneDepth (GPU simulation, last frame's main view depth) or RainOcclusion (GPU simulation, Kill only, the scene's rain occlusion map)" )
        VFXCollisionMethod _method{ VFXCollisionMethod::PhysicsRaycast };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "SceneDepth: how far behind the depth surface still counts as a hit (required above 0 for SceneDepth)" )
        float32 _depthThickness{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Share of the normal speed kept after a bounce (0 = stops on the surface)" )
        float32 _restitution{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Share of the tangent speed lost on a bounce" )
        float32 _friction{ 0.0f };
        PROPERTY( Tooltip = "Physics layers the particles collide with (bit per layer, PhysicsRaycast only)" )
        uint32 _layerMask{ 0xFFFFFFFFu };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Particles are only born where nothing lies within this distance straight above (precipitation stays out of high halls, PhysicsRaycast only); 0 does not look" )
        float32 _openSkyDistance{ 0.0f };

        /** @brief 충돌이 꺼져 있으면 둘 다, 켜져 있으면 방법이 정한 곳 하나입니다. */
        VFXSimulationTargetSet getSupportedTargets() const;
    };

    /**
     * @brief 파티클 라이트입니다. 살아 있는 입자 중 앞의 `_maxLights` 개가 점광 하나씩을 냅니다(언리얼 Niagara Light Renderer).
     * @details 빛 색은 입자 색(RGB), 세기는 `_intensity` × 입자 알파, 반경은 `_radius` × 방출기 배율이다. `_maxLights` 가 0 이면 빛을 내지 않는다.
     *          CPU 방출기의 빛은 게임 스레드가 씬 라이트 목록에 붙이고(`GPULightBuffer::collectSceneLights`), GPU 방출기의 빛은 시뮬레이션 컴퓨트가 라이트 버퍼의 GPU 구간에
     *          쓴다(`GPULightBuffer` 의 구간, vfx_simulate.hlsl). 둘 다 점광이고 그림자가 없으며 라이트 그리드(`LightGrid`)에 들어간다.
     *          GPU 방출기의 빛은 GPU 라이트 그리드 생산자(`gv_lightCulling=GPU`, Shipping 은 고정)에서만 그려진다 — 다른 생산자에서는 오류를 한 번 남기고 그리지 않는다.
     *          GPU 구간이 받는 슬롯 합에는 상한(`GPULightBuffer::kMaxGPULight`)이 있다 — 넘는 방출기는 빛이 없고 오류를 한 번 남긴다.
     */
    REFLECT()
    struct SW_API VFXLightDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Tooltip = "Particles that emit a point light (0 = no lights)" )
        uint32 _maxLights{ 0 };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Light radius in emitter space (required when _maxLights is above 0)" )
        float32 _radius{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Light intensity, multiplied by the particle alpha (required when _maxLights is above 0)" )
        float32 _intensity{ 0.0f };

        /**
         * @brief 어느 쪽에서도 돕니다 — CPU 는 씬 라이트 목록에, GPU 는 라이트 버퍼의 GPU 구간에 빛을 냅니다. 깊이 충돌(GPU 전용)과 함께 있으면 GPU 로 돈다.
         */
        VFXSimulationTargetSet getSupportedTargets() const { return VFXSimulationTargetSet::makeAll(); }
    };

    /**
     * @brief 입자가 태어나는 자리와 바깥쪽 속도입니다(언리얼 Niagara Shape Location + Add Velocity from Point, 유니티 Shape 모듈).
     * @details 난수 셋으로 방출기 공간의 자리를 고른다. 식은 CPU · GPU 가 함께 컴파일하는 `VFXModuleMath::computeSpawnOffset`(vfx_module_math.hlsli) 하나다.
     *          `_radiusThickness` 는 유니티 Radius Thickness 와 같은 뜻이다. 1 이면 부피 전체, 0 이면 겉면(원판은 테두리)만이다.
     */
    REFLECT()
    struct SW_API VFXSpawnShapeDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Shape particles are born in" )
        VFXSpawnShape _type{ VFXSpawnShape::Box };
        PROPERTY( Units = m, Tooltip = "Box: half size around the emitter (zero = the emitter point)" )
        float3 _halfExtents{};
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Sphere and Circle: radius. Cone: length from the apex" )
        float32 _radius{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Share of the radius filled from the outside in (1 = the whole volume, 0 = the surface only)" )
        float32 _radiusThickness{ 1.0f };
        PROPERTY( Min = 0.0, Max = 3.1415926, Units = rad, Tooltip = "Cone: half angle around +Y" )
        float32 _coneAngle{ 0.0f };
        PROPERTY( Units = "m/s", Tooltip = "Speed added away from the emitter point (Cone: along the spawn direction)" )
        float32 _outwardSpeed{ 0.0f };

        /**
         * @brief 난수 @p u0 ~ @p u2([0, 1))로 방출기 공간의 자리를 고릅니다. @p outDirection 은 바깥쪽 방향(길이 1, 방향이 없으면 0)입니다.
         * @details 원판은 @p u2 를 쓰지 않지만 부르는 쪽은 늘 난수 셋을 뽑는다. 그래야 뒤 모듈의 수열이 모양과 무관하다.
         */
        [[nodiscard]] float3 computeOffset( float32 u0, float32 u1, float32 u2, float3& outDirection ) const;
        /** @brief 어느 쪽에서도 돕니다(GPU 는 같은 식을 매개변수 행으로 받는다). */
        VFXSimulationTargetSet getSupportedTargets() const { return VFXSimulationTargetSet::makeAll(); }
    };

    /**
     * @brief 빌보드 입자의 회전과 각속도입니다(언리얼 Niagara Sprite Rotation + Rotation Rate, 유니티 Start Rotation · Rotation over Lifetime).
     * @details 각은 태어날 때의 각 + 각속도 × 나이다(감쇠 없음). 결과는 `GPUParticle::_rotationLife.x` 이고 particle.hlsl 이 화면 평면에서 돌린다.
     */
    REFLECT()
    struct SW_API VFXRotationDef
    {
        REFLECT_BODY();

        PROPERTY( Units = rad, Tooltip = "Lower bound of the angle at birth" )
        float32 _angleMin{ 0.0f };
        PROPERTY( Units = rad, Tooltip = "Upper bound of the angle at birth" )
        float32 _angleMax{ 0.0f };
        PROPERTY( Units = "rad/s", Tooltip = "Lower bound of the angular velocity" )
        float32 _angularVelocityMin{ 0.0f };
        PROPERTY( Units = "rad/s", Tooltip = "Upper bound of the angular velocity" )
        float32 _angularVelocityMax{ 0.0f };

        /** @brief 어느 쪽에서도 돕니다. */
        VFXSimulationTargetSet getSupportedTargets() const { return VFXSimulationTargetSet::makeAll(); }
    };

    /**
     * @brief 군집(분리 · 정렬 · 응집 · 장애물 회피)입니다(언리얼 Niagara Boids + Neighbor Grid 3D). GPU 방출기만 돌립니다.
     * @details 이웃 반지름이 0 이면 꺼진 것입니다. 입자 위치에만 영향을 주고 강체를 밀지 않습니다. 자리 · 반지름은 시뮬레이션 공간입니다.
     */
    REFLECT()
    struct SW_API VFXBoidsDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m, Tooltip = "How far a particle sees neighbors (0 = flocking off)" )
        float32 _neighborRadius{ 0.0f };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Neighbors closer than this push apart (not above the neighbor radius)" )
        float32 _separationRadius{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Acceleration away from close neighbors" )
        float32 _separationWeight{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "How fast the velocity follows the neighbors' average (1/s)" )
        float32 _alignmentWeight{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Acceleration toward the neighbors' centre per metre" )
        float32 _cohesionWeight{ 0.0f };
        PROPERTY( Min = 0.0, Units = "m/s", Tooltip = "Speed limit (0 = none)" )
        float32 _maxSpeed{ 0.0f };
        PROPERTY( Tooltip = "Centre of a sphere the flock avoids (emitter space)" )
        float3 _avoidCenter{};
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Radius of the sphere the flock avoids (0 = none)" )
        float32 _avoidRadius{ 0.0f };
        PROPERTY( Min = 0.0, Units = "m/s2", Tooltip = "Acceleration away from the avoided sphere" )
        float32 _avoidWeight{ 0.0f };

        bool isEnabled() const { return _neighborRadius > 0.0f; }
        /** @brief 켜져 있으면 GPU 만, 꺼져 있으면 둘 다입니다. */
        VFXSimulationTargetSet getSupportedTargets() const
        {
            return isEnabled() ? VFXSimulationTargetSet::makeOnly( ProcessorType::GPU ) : VFXSimulationTargetSet::makeAll();
        }
    };

    /**
     * @brief 중력 밖의 힘인 항력과 컬 노이즈 난류입니다(언리얼 Niagara Drag · Curl Noise Force, 유니티 Noise 모듈, Godot turbulence).
     * @details 단계 하나는 속도 += 중력 × dt, 속도 += 난류(자리) × dt, 속도 ×= 항력 배율, 자리 += 속도 × dt 순서다(vfx_simulate.hlsl `integrateParticle` 과 같다).
     *          난류 · 항력 식은 CPU · GPU 가 함께 컴파일하는 `VFXModuleMath`(vfx_module_math.hlsli) 하나다. 난류는 값 노이즈 세 채널의 컬이라 발산이 없어 입자가 한곳에 모이지 않는다.
     *          주파수는 노이즈를 읽는 자리에만 곱해서 세기가 주파수와 무관한 가속(m/s2)이다.
     */
    REFLECT()
    struct SW_API VFXForceDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Linear drag: share of the speed lost per second" )
        float32 _drag{ 0.0f };
        PROPERTY( Min = 0.0, Units = "m/s2", Tooltip = "Curl noise turbulence acceleration (0 = off)" )
        float32 _turbulenceStrength{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Turbulence noise cells per metre (required above 0 when the strength is set)" )
        float32 _turbulenceFrequency{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Share of the difference to the scene wind (WindComponent) closed per second (0 = ignores wind)" )
        float32 _windResponse{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Scale on scene force fields - zone physics fields and radial impulses (0 = ignores them)" )
        float32 _fieldScale{ 0.0f };

        /** @brief 씬의 바람 · 힘장을 읽으면 true 입니다(`ForceFieldSubsystem`). */
        bool needsEnvironment() const { return _windResponse > 0.0f || _fieldScale > 0.0f; }
        /** @brief 모아 둔 힘장 @p collectedCount 개 가운데 입자마다 볼 수입니다. 배율이 0 이면 0 입니다 — 바람만 받는 방출기가 입자마다 필드 깊이를 구하고 버리지 않게. */
        uint32 computeFieldCount( uint32 collectedCount ) const { return _fieldScale > 0.0f ? collectedCount : 0u; }
        /** @brief 시뮬레이션 공간 @p position 의 난류 가속(세기를 곱한 값)입니다. 세기가 0 이면 0 입니다. */
        [[nodiscard]] float3 computeTurbulence( const float3& position ) const;
        /** @brief 단계 @p stepSeconds 의 항력 배율입니다(0 ~ 1). */
        [[nodiscard]] float32 computeDragFactor( float32 stepSeconds ) const;
        /** @brief 어느 쪽에서도 돕니다. */
        VFXSimulationTargetSet getSupportedTargets() const { return VFXSimulationTargetSet::makeAll(); }
    };

    /** @brief 한 번에 터뜨리는 입자 묶음입니다. */
    REFLECT()
    struct SW_API VFXBurstDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s, Tooltip = "Emitter time the burst fires at (seconds since the emitter started or looped)" )
        float32 _time{ 0.0f };
        PROPERTY( Min = 0, Tooltip = "Particles spawned at once" )
        uint32 _count{ 0 };
    };

    /**
     * @brief 색 네 채널의 수명 커브입니다. 입력은 입자 수명의 비율(0..1), 출력은 채널 값입니다. 네 커브 모두 키가 있어야 합니다.
     * @details RGB 는 선형 HDR 값이라 sRGB 로 풀지 않는다(1 을 넘는 키가 블룸 세기다 — 나이아가라 색 커브의 FLinearColor 와 같다). 틴트 사용자 파라미터도 선형 곱이다.
     *          `ColorGradient` 메타는 편집기가 네 칸(선언 차례 R · G · B · A)을 그래디언트 하나로 보게 한다(`CatalogGradient`, 유니티 Gradient 처럼 칸 이름이 아니라 형식이 정한다).
     */
    REFLECT( Meta = "ColorGradient" )
    struct SW_API VFXColorCurveDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Red over particle life ratio" )
        FloatCurve _red{};
        PROPERTY( Tooltip = "Green over particle life ratio" )
        FloatCurve _green{};
        PROPERTY( Tooltip = "Blue over particle life ratio" )
        FloatCurve _blue{};
        PROPERTY( Tooltip = "Alpha over particle life ratio" )
        FloatCurve _alpha{};
    };

    /**
     * @brief 효과의 사용자 파라미터 하나입니다(언리얼 Niagara User Parameters). 이름과 기본값을 효과가 적고, 컴포넌트가 값을 덮습니다.
     * @details 값은 float4 하나이고 방출기가 이름으로 묶는다(`VFXEmitterDef::_tintParameter` · `_sizeParameter`). 효과를 다시 읽지 않고 값만 바뀌므로 재생 중에 바꿔도 입자가 끊기지 않는다.
     */
    REFLECT()
    struct SW_API VFXUserParameterDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Meta = "NotLocalizable", Tooltip = "Parameter name the emitters bind to and the component overrides" )
        string _name{};
        PROPERTY( Tooltip = "Value; emitters read the channels their binding needs (tint uses all four, size uses x)" )
        float4 _value{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    /**
     * @struct VFXEmitterDef
     * @brief 방출기 하나입니다. 생성률과 버스트로 입자를 만들고, 수명 · 초기 속도 범위 · 중력으로 움직이며, 크기와 색은 수명 커브를 따릅니다.
     * @details 풀 크기(`_maxParticles`)는 데이터가 정합니다 — 풀은 고정 크기이고, 차면 새 입자를 만들지 않습니다(`VFXCPUSimulation`).
     */
    REFLECT()
    struct SW_API VFXEmitterDef
    {
        REFLECT_BODY();

        /// @brief GPU 방출기가 정렬할 수 있는 입자 수입니다(모든 정렬 모드 — 워크그룹 하나의 바이토닉 정렬, vfx_particle_sort.hlsl 의 SW_SORT_MAX_ELEMENTS 와 같은 정의).
        static constexpr uint32 kMaxGPUSortedParticles = SW_GPU_SORT_GROUP_ELEMENTS;
        /**
         * @brief 군집(`_boids`) 방출기의 풀 상한입니다. 격자 순서 짓기(vfx_simulate.hlsl passGridOrder)의 비용이 한 칸에 든 입자 수의 제곱이라, 무리가 한 칸에 몰려도 단계마다 6,700 만 번 방문에서 멈춘다.
         * @details shortcut: 이 상한, 더 큰 무리가 필요하면 칸별 정렬(접두사 합)로 바꿔 비용을 입자 수에 비례하게 한 뒤 올린다.
         */
        static constexpr uint32 kMaxGPUBoidParticles = 8192;

        PROPERTY( InheritKey, Meta = "NotLocalizable", Tooltip = "Emitter name, unique inside the effect; a _base variant matches emitters by it" )
        string _name{};
        PROPERTY( Tooltip = "Shape each particle draws as" )
        VFXRenderMode _renderMode{ VFXRenderMode::Billboard };
        PROPERTY( Tooltip = "Particle texture (required for Billboard and Ribbon, must be empty for Mesh)" )
        AssetRef<Texture2D> _texturePath;
        PROPERTY( Tooltip = "How particle colour blends with the scene (Billboard and Ribbon; Mesh uses its material)" )
        VFXBlendMode _blendMode{ VFXBlendMode::Alpha };
        PROPERTY( Tooltip = "Order particles are drawn in (alpha-blended Billboard only; a GPU emitter sorts at most kMaxGPUSortedParticles)" )
        VFXSortMode _sortMode{ VFXSortMode::None };
        PROPERTY( Tooltip = "Billboard alignment, flipbook and soft fade (Billboard render mode only)" )
        VFXSpriteDef _sprite{};
        PROPERTY( Tooltip = "Mesh and material of each particle (Mesh render mode only)" )
        VFXMeshRenderDef _mesh{};
        PROPERTY( Tooltip = "Once stops after _duration, Loop restarts the emitter (PingPong is rejected: emission cannot run backwards)" )
        LoopMode _loopMode{}; // 0 = Once

        PROPERTY( Min = 1, Tooltip = "Fixed pool size; no new particles are made while the pool is full (required)" )
        uint32 _maxParticles{ 0 };
        PROPERTY( Min = 0.0, Tooltip = "Emission length in seconds (required)", Units = s )
        Duration _duration{};
        PROPERTY( Min = 0.0, Tooltip = "Particles per second while emitting" )
        float32 _spawnRate{ 0.0f };
        PROPERTY( Tooltip = "Particle bursts at fixed emitter times" )
        vector<VFXBurstDef> _bursts{};

        PROPERTY( Min = 0.0, Tooltip = "Shortest particle life (required)", Units = s )
        Duration _lifetimeMin{};
        PROPERTY( Min = 0.0, Tooltip = "Longest particle life (required)", Units = s )
        Duration _lifetimeMax{};
        PROPERTY( Tooltip = "Where particles are born around the emitter and the outward speed they get" )
        VFXSpawnShapeDef _shape{};
        PROPERTY( Tooltip = "Space the particles live in: Local follows the emitter, World stays where each particle was born (gravity is along the world axes)" )
        VFXSimulationSpace _space{ VFXSimulationSpace::Local };
        PROPERTY( Tooltip = "Per-axis lower bound of the initial velocity" )
        float3 _velocityMin{};
        PROPERTY( Tooltip = "Per-axis upper bound of the initial velocity" )
        float3 _velocityMax{};
        PROPERTY( Tooltip = "Acceleration added to every particle (metres per second squared)" )
        float3 _gravity{};
        PROPERTY( Tooltip = "Drag and curl noise turbulence" )
        VFXForceDef _force{};
        PROPERTY( Tooltip = "Billboard angle at birth and angular velocity" )
        VFXRotationDef _rotation{};
        PROPERTY( Tooltip = "Flocking with neighbor particles (GPU only, visual only; the pool holds at most kMaxGPUBoidParticles)" )
        VFXBoidsDef _boids{};

        PROPERTY( Tooltip = "Particle size over life ratio (required)" )
        FloatCurve _sizeOverLife{};
        PROPERTY( Tooltip = "Particle colour over life ratio (required)" )
        VFXColorCurveDef _colorOverLife{};

        PROPERTY( Tooltip = "Collision with the 3D physics scene" )
        VFXCollisionDef _collision{};
        PROPERTY( Tooltip = "Point lights carried by the particles" )
        VFXLightDef _light{};

        PROPERTY( Meta = "NotLocalizable", Tooltip = "User parameter that multiplies the particle colour (all four channels); empty multiplies nothing" )
        string _tintParameter{};
        PROPERTY( Meta = "NotLocalizable", Tooltip = "User parameter whose x multiplies the particle size; empty multiplies nothing" )
        string _sizeParameter{};

        /**
         * @brief 칸의 기본값으로 만듭니다.
         * @details .cpp 에 두는 까닭: `AssetRef<Texture2D>` 칸은 만드는 자리에서 `Texture2D::kAssetType` 이 완전해야 한다 — 이 헤더가 `Texture2D.h`(RHI)를 include 하지 않게
         *          .cpp 만 읽는다(`AssetRef.h` 의 규칙, 게임이 보는 헤더의 타깃 가드).
         */
        VFXEmitterDef();

        /** @brief 커브를 시각 순으로 정렬하고 자동 접선을 다시 셉니다. 파일을 읽은 뒤 `validate` 전에 부릅니다. */
        void sortCurves();
        /**
         * @brief 이 방출기가 돌 수 있는 곳 — 모든 모듈 칸이 선언한 대상의 교집합입니다. 비면 검증이 로드를 실패시킵니다.
         * @details 칸마다 한 줄인 모듈 표(VFXEffectDef.cpp)가 원본이다. 칸을 더하고 줄을 빠뜨리면 `VFXEffectDefTest.EveryEmitterFieldDeclaresItsTargets` 가 진다
         *          (리플렉션의 칸 목록과 표를 맞춘다). 언리얼 Niagara 의 라이트 렌더러는 CPU 전용이지만 이 엔진은 GPU 구간으로 GPU 방출기의 빛도 낸다(`VFXLightDef`).
         */
        [[nodiscard]] VFXSimulationTargetSet computeSupportedTargets() const;
        /** @brief @p target 을 지원하지 않는 첫 모듈 칸의 이름입니다(로그용). 모두 지원하면 nullptr 입니다. */
        [[nodiscard]] const utf8* findModuleExcluding( ProcessorType target ) const;
        /**
         * @brief 모든 모듈이 입자의 수명을 `_lifetimeMax` 보다 늘리지 않으면 true 입니다(충돌의 없애기처럼 줄이는 것은 된다).
         * @details GPU 방출기가 입자 수를 모른 채 "끝났다" 를 일정에서 구하는 근거다(`VFXGPUEmitter::isFinished`). 모듈 표의 줄이 선언한다.
         */
        [[nodiscard]] bool isLifetimeBoundedByMax() const;
        /** @brief 칸 하나하나의 값을 봅니다. 틀린 곳마다 방출기 이름을 붙여 @p context 에 오류를 적습니다. */
        void validate( ValidationContext& context ) const;

    private:
        friend struct VFXEmitterDefTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 모듈 표에 @p fieldName 칸의 줄이 있으면 true 입니다(테스트가 리플렉션 칸 목록과 맞춘다). */
        [[nodiscard]] static bool hasModuleRow( string_view fieldName );
    };

    /**
     * @struct VFXEffectDef
     * @brief `*.vfx.xml` 하나입니다. 방출기 목록을 갖습니다.
     * @details 읽다가 틀리면 빈 효과가 남습니다(반쯤 찬 효과를 남기지 않는다).
     *          변형은 루트의 `_base="<부모 효과>"` 로 적고 다른 칸만 쓴다. 방출기는 이름으로 합친다(언리얼 Niagara 부모 이미터 — 합치기는 `DataInheritance`, 규칙은 `InheritKey` 한 줄이다).
     * @code
     *     <VFXEffectDef>
     *       <_emitters>
     *         <VFXEmitterDef _name="Sparks" _texturePath="game/vfx/spark.dds" _blendMode="Additive" _maxParticles="64" _duration="1"
     *                        _spawnRate="40" _lifetimeMin="0.4" _lifetimeMax="0.8" _velocityMin="-1, 2, -1" _velocityMax="1, 4, 1" _gravity="0, -9.8, 0">
     *           <_sizeOverLife><_keys><FloatCurveKey _time="0" _value="0.1"/><FloatCurveKey _time="1" _value="0"/></_keys></_sizeOverLife>
     *           ...
     *         </VFXEmitterDef>
     *       </_emitters>
     *     </VFXEffectDef>
     * @endcode
     */
    REFLECT()
    struct SW_API VFXEffectDef : public ReflectedXMLAsset<VFXEffectDef>
    {
        REFLECT_BODY();
        friend struct AssetTypeLoader;

        /** @brief 효과 파일의 접미사입니다. 데이터 종류 표(`SW_ASSET_TYPE`)가 이 값으로 파일을 찾습니다. */
        static constexpr string_view kExtension = ".vfx.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kAssetSuffixes[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `VFXEffectDef.cpp` 의 캐시 등록 줄 `SW_SHARED_ASSET_CACHE`). */
        static constexpr AssetTypeDesc kAssetType{ "VFXEffectDef", kAssetSuffixes, static_cast<uint32>( SW_COUNT_OF( kAssetSuffixes ) ), {}, 0, {} };

        PROPERTY( Tooltip = "Emitters; each one is a separate transparent sort candidate" )
        vector<VFXEmitterDef> _emitters{};
        PROPERTY( Tooltip = "User parameters the emitters bind by name and the component overrides at run time" )
        vector<VFXUserParameterDef> _userParameters{};

        /** @brief XML 글의 효과입니다(에디터가 저장하지 않은 편집을 미리 본다 — `VFXComponent::setEffect`). 읽기 규칙은 파일과 같고 실패하면 오류를 남기고 nullptr 입니다. */
        [[nodiscard]] static shared_ptr<const VFXEffectDef> createFromXMLText( string_view xmlText, string_view sourceLabel );
        /** @brief 사용자 파라미터입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const VFXUserParameterDef* findUserParameter( string_view name ) const;
        /** @brief 방출기가 하나 이상이고 이름이 겹치지 않으며 방출기마다 `VFXEmitterDef::validate` 를 통과하고, 사용자 파라미터 이름이 겹치지 않고 방출기의 묶음이 있는 이름인지 봅니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 읽은 뒤 단계입니다(`ReflectedXMLFile::finishAsset`, 검사 뒤). 커브를 정렬하고, 한쪽에서만 도는 방출기와 풀이 찰 수 있는 방출기를 로그로 알립니다. */
        [[nodiscard]] bool postLoad( string_view sourceLabel );

    private:
        /** @brief 에셋 id 읽기는 종류의 로더(공유 캐시)만 부른다. 쓰는 쪽은 `SharedAssetCache<VFXEffectDef>::load` 로 한 벌을 쥔다. */
        using ReflectedXMLAsset<VFXEffectDef>::loadFromAsset;
    };

    /**
     * @brief 효과를 경로마다 한 벌 나눠 줍니다("VFXEffectDef", 인스턴스화는 `VFXEffectDef.cpp`).
     * @details 다시 읽기는 떼어 낸다(`Detach`) — 시뮬레이션과 렌더 스레드가 방출기 정의를 효과의 별칭 포인터로 쥐므로 쥔 객체를 제자리에서 바꾸지 않는다.
     *          핫 리로드는 효과 경로 칸을 가진 컴포넌트에 알리고(`onPropertyChanged`) 컴포넌트가 새 객체를 받는다(언리얼 Niagara 시스템 에셋 한 벌 · 유니티 프리팹 파티클 한 벌, 기억에 의존).
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, VFXEffectDef );
} // namespace sw
