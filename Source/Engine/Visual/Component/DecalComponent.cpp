#include "pch.h"

#include "Engine/Visual/Component/DecalComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/Prefab/PrefabCache.h"

namespace sw
{
    namespace
    {
        struct DecalComponentInternal
        {
            static constexpr float32 kDefaultRoughness       = 0.8f;   ///< 흙 · 아스팔트 · 칠 자국의 거칠기
            static constexpr float32 kDefaultFadeStartCosine = 0.3f;   ///< 투영 축과 약 72 도를 넘는 면(가파른 벽)부터 사라진다
            static constexpr float32 kMaxFadeStartCosine     = 0.999f; ///< 1 이면 페이드 폭이 0 이라 나눗셈이 터진다
        };
    } // namespace

    float4x4 DecalComponent::computeSurfaceWorld( const float3& point, const float3& normal, float32 angle, float32 size, float32 depth )
    {
        // 법선에 가장 덜 나란한 축에서 접선을 만든다(행-벡터: 행 0 · 1 · 2 가 상자의 축).
        const float3 up        = float3{ normal }.normalize();
        const float3 reference = MathUtil::abs( up._y ) < MathUtil::abs( up._x ) ? float3{ 0.0f, 1.0f, 0.0f } : float3{ 1.0f, 0.0f, 0.0f };
        const float3 tangent   = reference.cross( up ).normalize();
        const float3 bitangent = tangent.cross( up );
        const float3 right     = tangent * MathUtil::cos( angle ) + bitangent * MathUtil::sin( angle );
        const float3 forward   = right.cross( up );
        float4x4     world     = float4x4::Identity;
        world._11              = right._x * size;
        world._12              = right._y * size;
        world._13              = right._z * size;
        world._21              = up._x * depth;
        world._22              = up._y * depth;
        world._23              = up._z * depth;
        world._31              = forward._x * size;
        world._32              = forward._y * size;
        world._33              = forward._z * size;
        world.setTranslation( point );
        return world;
    }

    GameObject* DecalComponent::spawnOnSurface( GameObjectManager& manager, const string& prefabPath, const float4x4& world )
    {
        AssetManager* const   pAssets = manager.findAssetManager();
        GameObject* const     pDecal  = pAssets != nullptr ? pAssets->getAssetCache<PrefabCache>().spawn( &manager, prefabPath, SpawnLifetime::Persistent ) : nullptr;
        SceneComponent* const pScene  = pDecal != nullptr ? pDecal->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Decal.SpawnFailed", "Decal prefab '%#' could not be spawned or has no scene component", prefabPath.c_str() );
            return nullptr;
        }
        pScene->setWorldTransform( world );
        return pDecal;
    }

    DecalComponent::DecalComponent()
        : _albedoTexture{}
        , _normalTexture{}
        , _color{ 1.0f, 1.0f, 1.0f, 1.0f }
        , _roughness{ DecalComponentInternal::kDefaultRoughness }
        , _metallic{ 0.0f }
        , _normalStrength{ 1.0f }
        , _fadeStartCosine{ DecalComponentInternal::kDefaultFadeStartCosine }
        , _sortOrder{ 0 }
        , _channels{ DecalChannels::All }
        , _renderLayerMask{ 1u }
        , _lifetimeSeconds{}
        , _fadeOutSeconds{}
        , _rainWashPerSecond{ 0.0f }
        , _ageSeconds{ 0.0f }
        , _washedRatio{ 0.0f }
    {
    }

    void DecalComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        setCanEverTick( _lifetimeSeconds > Duration::zero() ); // 시간 수명이 있을 때만 틱이 나이를 센다 — 비 씻김은 날씨 시스템이 넣는다
    }

    void DecalComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        if ( context.getDeltaTime().count() <= 0.0f || _lifetimeSeconds <= Duration::zero() )
            return;
        _ageSeconds += context.getDeltaTime().count();
        if ( _ageSeconds >= static_cast<float32>( _lifetimeSeconds.toSeconds() ) )
        {
            // 틱(워커) 안에서 오브젝트를 지우지 않는다 — 틱 뒤 게임 스레드에서 핸들로 다시 찾아 정리한다(그 사이 지워졌으면 부르지 않는다).
            context.deferPostTickOnComponent( *this, []( DecalComponent& decal )
            { decal.removeWhenGone(); } );
        }
    }

    void DecalComponent::setLifetime( Duration lifetimeSeconds, Duration fadeOutSeconds )
    {
        _lifetimeSeconds = lifetimeSeconds > Duration::zero() ? lifetimeSeconds : Duration::zero();
        _fadeOutSeconds  = fadeOutSeconds > Duration::zero() ? fadeOutSeconds : Duration::zero();
        setCanEverTick( _lifetimeSeconds > Duration::zero() );
    }

    void DecalComponent::applyRainWash( float32 rainStrength, float32 seconds )
    {
        if ( _rainWashPerSecond <= 0.0f || rainStrength <= 0.0f || seconds <= 0.0f )
            return;
        _washedRatio = MathUtil::saturate( _washedRatio + MathUtil::saturate( rainStrength ) * _rainWashPerSecond * seconds );
        if ( _washedRatio >= 1.0f )
            removeWhenGone();
    }

    float32 DecalComponent::computeOpacityScale() const
    {
        float32 life = 1.0f;
        if ( _lifetimeSeconds > Duration::zero() )
        {
            const float32 fadeOutSeconds = static_cast<float32>( _fadeOutSeconds.toSeconds() );
            const float32 remaining      = static_cast<float32>( _lifetimeSeconds.toSeconds() ) - _ageSeconds;
            life                         = fadeOutSeconds > 0.0f ? MathUtil::saturate( remaining / fadeOutSeconds ) : ( remaining > 0.0f ? 1.0f : 0.0f );
        }
        return life * ( 1.0f - _washedRatio );
    }

    void DecalComponent::removeWhenGone()
    {
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        if ( pOwner->getPrimarySceneComponent() == this )
            pOwner->destroy(); // 데칼 액터 — 오브젝트째(언리얼 DecalActor LifeSpan)
        else if ( GameObjectManager* const pManager = pOwner->getMutableManager(); pManager != nullptr )
            pManager->destroyComponent( this );
    }

    void DecalComponent::writeDrawData( DecalDrawData& outData ) const
    {
        outData._world        = getWorldMatrix();
        outData._worldToLocal = outData._world.invert();
        outData._color        = Color::decodeSRGB( _color ); // 적은 sRGB 색을 그리기 자료(선형)로 넘기는 자리(`Color` 의 적는 색 규칙)
        outData._color._w *= computeOpacityScale();
        outData._surface         = float4{ MathUtil::saturate( _roughness ), MathUtil::saturate( _metallic ), _normalStrength, MathUtil::clamp( _fadeStartCosine, -1.0f, DecalComponentInternal::kMaxFadeStartCosine ) };
        outData._albedoTexture   = _albedoTexture;
        outData._normalTexture   = _normalTexture;
        outData._sortOrder       = _sortOrder;
        outData._renderLayerMask = _renderLayerMask;
        // 노멀 텍스처가 없으면 노멀 칸을 덮지 않는다 — 덮으면 아래 면의 노멀이 상자 축으로 평평해진다.
        uint8 channels = static_cast<uint8>( _channels );
        if ( _normalTexture.isSet() == false )
            channels &= static_cast<uint8>( ~static_cast<uint8>( DecalChannels::Normal ) );
        outData._channels = channels;
    }
} // namespace sw
