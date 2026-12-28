#include "pch.h"

#include "Engine/World/Environment/Surface/GroundSurfaceComponent.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct GroundSurfaceComponentInternal
        {
            /** @brief 발 위에서 쏘기 시작하는 높이(m)입니다 — 발이 바닥에 조금 묻혀도 바닥을 맞힌다. */
            static constexpr float32 kProbeLift = 0.3f;
        };
    } // namespace

    bool GroundSurfaceComponent::trySampleUnder( GameObject& object, float32 probeLength, const SurfaceTypeCatalog& table, SurfaceSample& outSample )
    {
        GameObjectManager*    pManager = object.getMutableManager();
        const SceneComponent* pScene   = object.getPrimarySceneComponent();
        if ( pManager == nullptr || pScene == nullptr )
            return false;
        const float3 feet = pScene->getWorldPosition();
        return SurfaceSample::trySampleBelow( *pManager, table, feet + float3{ 0.0f, GroundSurfaceComponentInternal::kProbeLift, 0.0f }, feet - float3{ 0.0f, probeLength, 0.0f }, object.getObjectID(),
                                              false, outSample );
    }

    GroundSurfaceComponent::GroundSurfaceComponent( GameObject& owner )
        : Component{ owner }
        , _lastSample{}
        , _surfaceTypes{}
        , _groundType{}
        , _bSampledThisFrame{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void GroundSurfaceComponent::sampleGroundOnce()
    {
        if ( _bSampledThisFrame == SW_TRUE )
            return;
        sampleGround();
        _bSampledThisFrame = SW_TRUE;
    }

    void GroundSurfaceComponent::finishFrameSample()
    {
        if ( _bSampledThisFrame == SW_FALSE )
            sampleGround();
        _bSampledThisFrame = SW_FALSE;
    }

    void GroundSurfaceComponent::sampleGround()
    {
        GameObject& owner = getOwner();
        if ( _surfaceTypes == nullptr )
            _surfaceTypes = SurfaceTypeCatalog::findDefault(); // 읽지 못한 까닭은 findDefault 가 남겼다 — 다음 프레임에 다시 받는다
        _lastSample = SurfaceSample{};
        _groundType = hashed_string{};
        if ( _surfaceTypes == nullptr || trySampleUnder( owner, _probeLength, *_surfaceTypes, _lastSample ) == false )
            return;
        _groundType                               = _lastSample._pType->_name;
        CharacterControllerComponent* pController = owner.getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
            pController->applyMoveScale( _lastSample._pType->_moveScale );
    }
} // namespace sw
