#include "pch.h"

#include "Engine/Animation/Rig/RigJiggleNode.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"

namespace sw
{
    /** @brief 지글 노드(`type="Jiggle"`)의 속성 칸입니다. */
    REFLECT()
    struct RigJiggleNodeParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "group", Required )
        hashed_string _group{};
        PROPERTY( Name = "use_shared_colliders" )
        bool _bUseSharedColliders{ false };
        PROPERTY( ChildElement, NonEmpty, Name = "bones" )
        vector<hashed_string> _listBone{};
    };

    RigJiggleNode::RigJiggleNode()
        : RigNode{}
        , _listBoneName{}
        , _listBone{}
        , _chain{}
        , _group{}
        , _bUseSharedColliders{ SW_FALSE }
    {
    }

    unique_ptr<RigNode> RigJiggleNode::clone() const
    {
        unique_ptr<RigJiggleNode> node = make_unique<RigJiggleNode>( *this );
        node->reset();
        return node;
    }

    bool RigJiggleNode::parse( const XMLNode& element, ValidationContext& issues )
    {
        RigJiggleNodeParams params;
        if ( readParams( element, issues, params ) == false )
            return false;
        _group               = params._group;
        _bUseSharedColliders = params._bUseSharedColliders ? SW_TRUE : SW_FALSE;
        _listBoneName        = params._listBone;
        return _listBoneName.size() >= 2 || failParse( issues, "'bones' needs at least two bones (root and tip)" );
    }

    bool RigJiggleNode::bind( const RigBindContext& context )
    {
        return context.tryGetBones( _listBoneName, _listBone, true );
    }

    RigSpringSettings RigJiggleNode::makeSettings( const RigJiggleGroupParams& group, float32 motionScale )
    {
        const float32     looseness = ( 1.0f - MathUtil::saturate( group._stiffness ) ) * MathUtil::clamp( motionScale, 0.0f, RigCharacterInput::kMaxMotionScale );
        RigSpringSettings settings;
        settings._stiffness      = MathUtil::saturate( 1.0f - looseness );
        settings._damping        = group._damping;
        settings._gravityScale   = group._gravityScale * MathUtil::min( motionScale, 1.0f ); // 배율 0 이면 처짐도 없다(애니메이션 그대로)
        settings._particleRadius = group._particleRadius;
        settings._maxSwing       = group._maxSwing;
        return settings;
    }

    void RigJiggleNode::evaluate( RigEvaluateContext& context )
    {
        const RigCharacterInput&    input  = context._pInstance->getBodyInput();
        const RigJiggleGroupParams* pGroup = input.findJiggleGroup( _group );
        if ( pGroup == nullptr )
            return; // 묶음이 없는 것은 `validateGroups` 가 오류로 알렸다 — 프레임마다 다시 남기지 않는다
        const RigSpringSettings settings = makeSettings( *pGroup, input.getMotionScale() );
        const float3            impulse  = input.getFrameImpulse() * ( pGroup->_impulseScale * input.getMotionScale() );
        if ( impulse.getLengthSquared() > 0.0f )
            _chain.addVelocity( impulse, settings._fixedStep.toSecondsFloat32() );
        const vector<RigSpringCollider>&    listShared   = context._pInstance->getSharedColliders();
        const span<const RigSpringCollider> listCollider = _bUseSharedColliders == SW_TRUE ? span<const RigSpringCollider>( listShared.data(), listShared.size() ) : span<const RigSpringCollider>{};
        _chain.simulate( _listBone, settings, listCollider, context );
    }

    void RigJiggleNode::collectWrittenBones( vector<uint32>& inoutListBone ) const
    {
        inoutListBone.insert( inoutListBone.end(), _listBone.begin(), _listBone.end() );
    }

    bool RigJiggleNode::validateGroups( const RigInstance& instance, string_view label )
    {
        bool bValid = true;
        for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
        {
            const RigNode& node = instance.getNode( nodeIndex );
            if ( node.getTypeName().view() != kTypeName )
                continue;
            const hashed_string& group = static_cast<const RigJiggleNode&>( node ).getGroup();
            if ( instance.getBodyInput().findJiggleGroup( group ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Rig.JiggleGroupMissing", "Rig '%#': Jiggle node '%#' names group '%#' the body profile does not define - it stays still", label, node.getName().c_str(), group.c_str() );
            bValid = false;
        }
        return bValid;
    }

    bool RigJiggleNode::registerNodes( RigNodeRegistrySubsystem& registry )
    {
        static constexpr RigNodeRegistrySubsystem::Type kArrType[] = {
            { kTypeName, &RigNodeRegistrySubsystem::Type::create<RigJiggleNode> }  // 새 노드 틀이 없다. 묶음 이름(`group`)이 몸 프로필의 것이라 리그 창이 고를 수 없다(`validateGroups`)
        };
        return registry.registerNodes( kArrType );
    }
} // namespace sw

#include "RigJiggleNode.cpp.gen.inl"
