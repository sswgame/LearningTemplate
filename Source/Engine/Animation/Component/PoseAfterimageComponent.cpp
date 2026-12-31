#include "pch.h"

#include "Engine/Animation/Component/PoseAfterimageComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

namespace sw
{
    PoseAfterimageComponent::PoseAfterimageComponent( GameObject& owner )
        : Component{ owner }
        , _bCaptureOnBeginPlay{ SW_FALSE }
        , _bCapturing{ SW_FALSE }
        , _reserved{ 0 }
        , _listGhost{}
        , _sinceCapture{ 0.0f }
        , _pendingGhostStep{ 0.0f }
    {
    }

    void PoseAfterimageComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _opacityOverLife._listKey.empty() )
            SW_LOG_ERROR_ID( "PoseAfterimage.NoOpacityCurve", "Pose afterimage on '%#' has no opacity keys - afterimages stay invisible", getOwnerName().c_str() );
        // 사본 풀은 시작할 때 꺼 둔 채 만든다 — 틱 안에서 오브젝트를 만들지 않는다.
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        const uint32       count    = MathUtil::min( MathUtil::max( _maxGhosts, 1u ), kMaxGhostLimit );
        _listGhost.assign( count, Ghost{} );
        for ( uint32 ghostIndex = 0; ghostIndex < count && pManager != nullptr; ++ghostIndex )
        {
            StringBuilder<constant::buffer::kMax128> ghostName;
            ghostName.appendFormat( "%#_Afterimage%#", owner.getName().c_str(), ghostIndex );
            GameObject* pGhost = pManager->createGameObject( hashed_string( ghostName.view() ) );
            if ( pGhost == nullptr )
                continue;
            pGhost->setTransient( true ); // 세운 쪽이 다시 세우는 파생 — 세이브 · 상태 해시에 넣지 않는다(`GameObject::setTransient`)
            SkeletalMeshComponent* pMesh = pGhost->addComponent<SkeletalMeshComponent>();
            if ( pMesh != nullptr )
                pMesh->setMaterialPath( _materialPath );
            pGhost->setActive( false );
            _listGhost[ghostIndex]._object = pGhost->getHandle();
        }
        if ( _bCaptureOnBeginPlay == SW_TRUE )
            startCapturing();
    }

    void PoseAfterimageComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        for ( const Ghost& ghost : _listGhost )
        {
            if ( pManager != nullptr )
                pManager->destroyGameObject( ghost._object );
        }
        _listGhost.clear();
        _bCapturing = SW_FALSE;
        Component::onEndPlay();
    }

    void PoseAfterimageComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bCapturing == SW_FALSE && countVisibleGhosts() == 0 )
            return;
        // 사본은 다른 오브젝트다 — 사본 쓰기(끄기 · 불투명도 · 포즈 고정)는 틱 뒤 씬 서브시스템이 한 번에 한다. 그사이 흐른 시간은 쌓아 둔다.
        _pendingGhostStep += MathUtil::max( context.getDeltaTime().count(), 0.0f );
    }

    void PoseAfterimageComponent::advanceGhosts( GameObjectManager& manager )
    {
        if ( _pendingGhostStep <= 0.0f )
            return;
        const float32 step          = _pendingGhostStep;
        const float32 lifetime      = _lifetime.toSecondsFloat32(); // 나이는 float 누적기라 비교 쪽을 초로 바꾼다
        const float32 capturePeriod = _capturePeriod.toSecondsFloat32();
        _pendingGhostStep           = 0.0f;
        for ( Ghost& ghost : _listGhost )
        {
            if ( ghost._bVisible == false )
                continue;
            ghost._age += step;
            GameObject* pGhost = manager.resolveGameObject( ghost._object );
            if ( pGhost == nullptr )
            {
                ghost._bVisible = false; // 밖에서 지워진 사본이다 — 보이는 수에 남지 않게 빈 칸으로 돌린다
                continue;
            }
            if ( ghost._age >= lifetime )
            {
                ghost._bVisible = false;
                pGhost->setActive( false );
                continue;
            }
            SkeletalMeshComponent* pMesh = pGhost->getComponent<SkeletalMeshComponent>();
            if ( pMesh != nullptr )
            {
                const float3 tint = _color.toLinearRGB();
                pMesh->setCustomData( 0, float4{ tint._x, tint._y, tint._z, computeOpacity( _opacityOverLife, ghost._age / lifetime, _color._a ) } );
            }
        }
        if ( _bCapturing == SW_FALSE )
            return;
        _sinceCapture += step;
        if ( _sinceCapture >= capturePeriod )
        {
            _sinceCapture = 0.0f;
            capture();
        }
    }

    void PoseAfterimageComponent::startCapturing()
    {
        if ( _bCapturing == SW_TRUE )
            return;
        _bCapturing   = SW_TRUE;
        _sinceCapture = 0.0f;
        capture();
    }

    void PoseAfterimageComponent::stopCapturing()
    {
        _bCapturing = SW_FALSE;
    }

    uint32 PoseAfterimageComponent::countVisibleGhosts() const
    {
        uint32 visibleCount = 0;
        for ( const Ghost& ghost : _listGhost )
        {
            visibleCount += ghost._bVisible ? 1u : 0u;
        }
        return visibleCount;
    }

    float32 PoseAfterimageComponent::computeOpacity( const FloatCurve& opacityOverLife, float32 ageRatio, float32 baseAlpha )
    {
        const optional<float32> curve = opacityOverLife.evaluate( MathUtil::saturate( ageRatio ) );
        return MathUtil::saturate( curve.value_or( 0.0f ) * baseAlpha );
    }

    SkeletalMeshComponent* PoseAfterimageComponent::findSourceMesh() const
    {
        return getOwner().getComponent<SkeletalMeshComponent>();
    }

    void PoseAfterimageComponent::capture()
    {
        const SkeletalMeshComponent* pSource     = findSourceMesh();
        const bool                   bCanCapture = pSource != nullptr && _listGhost.empty() == false;
        if ( bCanCapture == false || pSource->findSkinSourceMesh() == nullptr )
            return; // 외형이 아직 메시를 입히지 않았다 — 다음 간격에 다시 본다
        // 빈 사본, 없으면 가장 오래된 사본을 다시 쓴다(고정 용량).
        Ghost* pPick = &_listGhost.front();
        for ( Ghost& ghost : _listGhost )
        {
            if ( ghost._bVisible == false )
            {
                pPick = &ghost;
                break;
            }
            if ( ghost._age > pPick->_age )
                pPick = &ghost;
        }
        SkeletalMeshComponent* pGhostMesh = findGhostMesh( *pPick );
        if ( pGhostMesh == nullptr )
            return;
        if ( pGhostMesh->findSkinSourceMesh() != pSource->findSkinSourceMesh() )
        {
            pGhostMesh->setSkeleton( pSource->getSharedSkeleton().snapshot() );
            pGhostMesh->setSkinSourceMesh( pSource->findSkinSourceMesh() );
        }
        // 포즈는 고정이다 — 사본에는 애니메이터가 없어 다음 프레임에도 이 포즈다.
        Pose shownPose;
        pSource->copyLocalPose( shownPose );
        if ( pGhostMesh->applyRewindPose( shownPose ) == false )
            return;
        pGhostMesh->setWorldTransform( pSource->getWorldMatrix() );
        const float3 tint = _color.toLinearRGB(); // 사용자 값 0 은 셰이더가 선형 색으로 그대로 쓴다
        pGhostMesh->setCustomData( 0, float4{ tint._x, tint._y, tint._z, computeOpacity( _opacityOverLife, 0.0f, _color._a ) } );
        pGhostMesh->getOwner().setActive( true );
        pPick->_age      = 0.0f;
        pPick->_bVisible = true;
        ++_captureCount;
    }

    SkeletalMeshComponent* PoseAfterimageComponent::findGhostMesh( Ghost& ghost )
    {
        GameObjectManager* pManager = findMutableManager(); // 틱 뒤(`advanceGhosts`)에서만 부른다
        GameObject*        pGhost   = pManager != nullptr ? pManager->resolveGameObject( ghost._object ) : nullptr;
        return pGhost != nullptr ? pGhost->getComponent<SkeletalMeshComponent>() : nullptr;
    }
} // namespace sw
