#include "pch.h"

#include "Engine/World/Physics/Component/RigidBody2DComponent.h"

#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/IPhysicsScene.h"

namespace sw
{
    namespace
    {
        struct RigidBody2DComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "RB2S" };
            /** @brief 감쇠 기본값입니다(Box2D `b2DefaultBodyDef` 의 기본 감쇠). */
            static constexpr float32 kDefaultDamping = 0.0f;
        };
    } // namespace
} // namespace sw

namespace sw
{
    RigidBody2DComponent::RigidBody2DComponent( GameObject& owner )
        : RigidBodyBaseComponent{ owner, RigidBody2DComponentInternal::kDefaultDamping }
        , _motion{ *this }
    {
    }

    void RigidBody2DComponent::setShapes( const vector<PhysicsShapeDesc2D>& listShape )
    {
        _listShape = listShape;
        requestRebuild();
    }

    void RigidBody2DComponent::setShape( const PhysicsShapeDesc2D& shape )
    {
        _listShape.assign( 1, shape );
        requestRebuild();
    }

    void RigidBody2DComponent::serializeState( StateIO& io )
    {
        _motion.serializeState( io, RigidBody2DComponentInternal::kStateFormat );
    }

    void RigidBody2DComponent::foldStateHash( Hasher& inoutBuilder ) const
    {
        RigidBodyBaseComponent::foldStateHash( inoutBuilder );
        _motion.foldStateHash( inoutBuilder );
    }

    void RigidBody2DComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() || getBodyType() != PhysicsBodyType::Dynamic )
            return;
        const float2 velocity = _motion.getLinearVelocity();
        const float3 linear   = link.mapDirection( float3{ velocity._x, velocity._y, 0.0f } );
        _motion.setLinearVelocity( float2{ linear._x, linear._y } );
        // Z 축 둘레 각속도 — 앞뒤를 뒤집는 링크에서는 부호가 바뀐다
        _motion.setAngularVelocity( link.mapDirection( float3{ 0.0f, 0.0f, _motion.getAngularVelocity() } )._z );
    }

    void RigidBody2DComponent::onRegister( GameObjectManager& manager )
    {
        RigidBodyBaseComponent::onRegister( manager );
        registerFixedStep<&RigidBody2DComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&RigidBody2DComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&RigidBody2DComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
    }

    void RigidBody2DComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        IPhysicsScene2D* pScene = _motion.beginFrame( context.getPhysics(), span<const PhysicsShapeDesc2D>{ _listShape.data(), _listShape.size() } );
        if ( pScene != nullptr )
            _motion.applyPendingCommand( *pScene, false );
    }

    void RigidBody2DComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        IPhysicsScene2D* pScene = _motion.stepKinematic( context );
        if ( pScene != nullptr )
            _motion.pushDynamic( *pScene, nullptr );
    }
} // namespace sw

namespace sw
{
    SW_COMPONENT_STATE_CODEC( RigidBody2DComponent )
} // namespace sw
