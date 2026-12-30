#include "pch.h"

#include "Editor/Base/Commands/Scene/LightProbeBakeInput.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/Rendering/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/World/Environment/Sky/SkyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

#include "shared/surface/shading_math.hlsli"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLightProbeBakeField{};
        template <>
        constexpr PrivateField<&LightProbeVolumeComponent::_bakeSampleCount> kLightProbeBakeField<struct BakeSampleCount>{};

        /// @brief 방향 수열의 씨앗 — 모든 프로브가 같은 방향을 쏜다(결정적이고, 이웃 프로브의 잡음이 같은 모양이라 보간에서 튀지 않는다).
        constexpr uint32 kProbeDirectionSeed = 0x2545F491u;

        /// @brief 레이의 최대 길이(m) — 이보다 먼 면은 하늘로 본다.
        constexpr float32 kMaxRayDistance = 1000.0f;

        /// @brief 닿은 면에서 그림자 레이를 띄우는 거리(m) — 그 면 자신에 닿지 않게 한다.
        constexpr float32 kSurfaceOffset = 0.01f;

        /** @brief 면에서 라이트 쪽으로 쏜 레이가 라이트보다 가까이에서 닿으면 가려진 것입니다. 방향광은 끝이 없다. */
        bool isOccluded( const IPhysicsScene3D& physics, const float3& origin, const float3& toLight, float32 distance )
        {
            const float32    maxDistance = ( distance < 0.0f ) ? kMaxRayDistance : MathUtil::max( distance - kSurfaceOffset, 0.0f );
            PhysicsCastHit3D hit;
            return maxDistance > 0.0f && physics.raycast( origin, toLight, maxDistance, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ); // 정적 콜라이더만 든 씬이다(`collectInput`)
        }
    } // namespace

    LightProbeBakeJob::LightProbeBakeJob()
        : _input{}
        , _grid{}
        , _listDirection{}
        , _weight{ 0.0f }
        , _nextProbeIndex{ 0 }
        , _bBegun{ SW_FALSE }
    {
    }

    expected<void> LightProbeBakeInput::collectInput( const Scene& scene, const LightProbeVolumeComponent& volume, unique_ptr<IPhysicsScene3D>& outOccluders,
                                                      LightProbeBakeInput& outInput )
    {
        outInput                          = LightProbeBakeInput{};
        const GameObjectManager* pObjects = scene.getObjectManager();
        // 플레이 씬이 아니라 정적 콜라이더만의 새 씬에 쏜다 — 편집 중에는 바디가 없고, 플레이 중이어도 움직이는 바디는 베이크에 들지 않는다.
        outOccluders = ( pObjects != nullptr ) ? pObjects->getSubsystem<ScenePhysicsSubsystem>().createStaticScene3D() : nullptr;
        if ( pObjects == nullptr || outOccluders == nullptr )
            return unexpected( Error{ Error::Type::Unsupported, "the physics service is not running - light probes are not baked without occlusion" } );
        outInput._pPhysics = outOccluders.get();
        // 하늘이 없으면 tryGetSky 가 세기 0 으로 비운다 — 빈 방향은 0 이다(폴백 없음).
        (void)SkyComponent::tryGetSky( *pObjects, outInput._sky );
        // 표본 수는 베이크만 읽는 칸이라 볼륨에 getter 를 두지 않는다.
        outInput._sampleCount  = kLightProbeBakeField<BakeSampleCount>.read( volume );
        outInput._bounceAlbedo = volume.getBounceAlbedo();
        GPULightBuffer::collectSceneLights( &scene, outInput._listLight );
        return {};
    }

    expected<void> LightProbeBakeJob::begin( const LightProbeGridLayout& layout, const LightProbeBakeInput& input )
    {
        *this                    = LightProbeBakeJob{};
        const bool bMissingInput = input._pPhysics == nullptr || input._sampleCount == 0 || layout.getProbeCount() == 0;
        if ( bMissingInput )
            return unexpected( Error{ Error::Type::InvalidArgument, "light probe bake needs a physics scene, at least one sample and at least one probe" } );
        _input = input;
        // 방향은 한 번만 만든다 — 모든 프로브가 같은 수열을 쓴다.
        _listDirection.reserve( input._sampleCount );
        DeterministicRandom32 random{ kProbeDirectionSeed };
        for ( uint32 sampleIndex = 0; sampleIndex < input._sampleCount; ++sampleIndex )
        {
            _listDirection.push_back( SH9Color::makeUniformSphereDirection( random ) );
        }
        _weight       = MathUtil::kSphereSolidAngle / static_cast<float32>( input._sampleCount );
        _grid._layout = layout;
        _grid._listProbe.assign( layout.getProbeCount(), SH9Color{} );
        _nextProbeIndex = 0;
        _bBegun         = SW_TRUE;
        return {};
    }

    bool LightProbeBakeJob::step( uint32 maxProbeCount )
    {
        if ( _bBegun == false )
            return false;
        const IPhysicsScene3D& physics = *_input._pPhysics;
        // 남은 수로 먼저 자른다 — `_nextProbeIndex + maxProbeCount` 는 큰 걸음(`UINT32_MAX` = "끝까지")에서 넘쳐 작은 끝이 되고 베이크가 끝나지 않았다.
        const uint32 endIndex = _nextProbeIndex + MathUtil::min( maxProbeCount, getProbeCount() - _nextProbeIndex );
        for ( ; _nextProbeIndex < endIndex; ++_nextProbeIndex )
        {
            const float3 probePosition = computeProbePosition( _grid._layout, _nextProbeIndex );
            SH9Color&    probe         = _grid._listProbe[_nextProbeIndex];
            for ( const float3& direction : _listDirection )
            {
                PhysicsCastHit3D hit;
                float3           radiance{ 0.0f, 0.0f, 0.0f };
                if ( physics.raycast( probePosition, direction, kMaxRayDistance, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) )
                {
                    // 닿은 면이 튕겨 보내는 빛 — 반사율 × 그 면이 받는 직접광(조명 식과 같은 단위).
                    const float3 surface = hit._point + hit._normal * kSurfaceOffset;
                    radiance             = LightProbeBakeInput::computeDirectLight( _input, surface, hit._normal ) * _input._bounceAlbedo;
                }
                else
                {
                    radiance = _input._sky.evaluateRadiance( direction ); // 스카이가 없으면 세기 0 이라 0 이다
                }
                probe.addSample( direction, radiance, _weight );
            }
        }
        return isDone();
    }

    bool LightProbeBakeJob::takeGrid( LightProbeGrid& outGrid )
    {
        if ( isDone() == false )
            return false;
        outGrid = std::move( _grid );
        _grid.clear();
        _bBegun = SW_FALSE;
        return true;
    }

    float3 LightProbeBakeJob::computeProbePosition( const LightProbeGridLayout& layout, uint32 probeIndex )
    {
        SW_CHECK_INDEX( probeIndex, layout.getProbeCount() ); // 빈 격자면 아래 나눗셈이 0 으로 나눈다
        const uint32 cellX = probeIndex % layout._countX;
        const uint32 cellY = ( probeIndex / layout._countX ) % layout._countY;
        const uint32 cellZ = probeIndex / ( layout._countX * layout._countY );
        return float3{ layout._origin._x + layout._spacing._x * static_cast<float32>( cellX ), layout._origin._y + layout._spacing._y * static_cast<float32>( cellY ),
                       layout._origin._z + layout._spacing._z * static_cast<float32>( cellZ ) };
    }

    float3 LightProbeBakeInput::computeDirectLight( const LightProbeBakeInput& input, const float3& position, const float3& normal )
    {
        float3 result{ 0.0f, 0.0f, 0.0f };
        for ( const GPULight& light : input._listLight )
        {
            float3  toLight{};
            float32 attenuation = 0.0f;
            float32 distance    = 0.0f;
            if ( tryComputeLightIncidence( light, position, toLight, attenuation, distance ) == false )
                continue;
            const float32 normalDotLight = MathUtil::max( normal.dot( toLight ), 0.0f );
            const float32 strength       = normalDotLight * attenuation * light._colorIntensity._w;
            if ( strength <= 0.0f )
                continue;
            if ( input._pPhysics != nullptr && isOccluded( *input._pPhysics, position, toLight, distance ) )
                continue;
            result += float3{ light._colorIntensity._x, light._colorIntensity._y, light._colorIntensity._z } * strength;
        }
        return result;
    }

    bool LightProbeBakeInput::tryComputeLightIncidence( const GPULight& light, const float3& position, float3& outToLight, float32& outAttenuation, float32& outDistance )
    {
        const uint32 lightType = light.getLightType();
        outToLight             = float3{ -light._directionType._x, -light._directionType._y, -light._directionType._z };
        outAttenuation         = 1.0f;
        outDistance            = -1.0f;
        // 받는 종류는 처리 표 하나가 정한다 — 면광원처럼 아래 식(점 근사)이 없는 종류는 표에 비트가 없다.
        if ( LightTypeTable::hasFeature( lightType, LightFeatureFlags::ProbeBake ) == false )
            return false;
        if ( lightType == shaderslot::kLightTypeDirectional )
            return true;

        // 점광과 스폿 — 반경에서 0 이 되는 (1 - d / r)² 창(역제곱이 아니다), 스폿은 원뿔을 곱한다. 식은 셰이더와 같은 파일(shading_math.hlsli)이다.
        const float3  delta    = float3{ light._positionRadius._x, light._positionRadius._y, light._positionRadius._z } - position;
        const float32 distance = delta.getLength();
        outToLight             = delta * ( 1.0f / MathUtil::max( distance, shadermath::kLightFalloffEpsilon ) );
        outDistance            = distance;
        outAttenuation         = shadermath::ShadingMath::computeRadiusFalloff( distance, light._positionRadius._w );
        if ( lightType == shaderslot::kLightTypeSpot )
        {
            const float3 lightForward{ light._directionType._x, light._directionType._y, light._directionType._z };
            outAttenuation *= shadermath::ShadingMath::computeSpotConeFalloff( lightForward.dot( outToLight * -1.0f ), light._params._y, light._params._z );
        }
        return true;
    }
} // namespace sw
