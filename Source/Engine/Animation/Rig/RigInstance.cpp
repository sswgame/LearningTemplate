#include "pch.h"

#include "Engine/Animation/Rig/RigInstance.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Foundation/EngineConstants.h"

namespace sw
{
    namespace
    {
        /** @brief 본 모델 변환 위에 본 기준 오프셋을 적용합니다(행 벡터이므로 오프셋이 먼저). @p bScaled 면 오프셋 이동에 본 스케일을 곱합니다. */
        void composeOnBone( RigPoseBuffer& pose, uint32 bone, const float3& offsetPosition, const quaternion& offsetRotation, bool bScaled,
                            float3& outPosition, quaternion& outRotation )
        {
            const quaternion boneRotation = pose.getModelRotation( bone );
            float3           local        = offsetPosition;
            if ( bScaled )
            {
                const float3 scale = pose.getModelScale( bone );
                local              = float3::multiply( local, scale );
            }
            outPosition = pose.getModelPosition( bone ) + float3::transform( local, boneRotation );
            outRotation = ( boneRotation * offsetRotation ).normalize();
        }
    } // namespace
} // namespace sw

namespace sw
{
    RigInstance::RigInstance()
        : _asset{}
        , _listTargetDef{}
        , _listTargetValue{}
        , _listTargetAnchor{}
        , _listTargetOffset{}
        , _listContact{}
        , _listNode{}
        , _listNodeWrittenBone{}
        , _listNodeLODFade{}
        , _listSlotWeight{}
        , _listMorphWeight{}
        , _listSharedCollider{}
        , _listBlendScratch{}
        , _pose{}
        , _bodyInput{}
        , _space{}
        , _pCurveSource{ nullptr }
        , _worldGravity{ 0.0f, -constant::physics::kDefaultGravity, 0.0f }
        , _pendingDeltaSeconds{ 0.0f }
        , _evaluationCount{}
    {
    }

    RigInstance::~RigInstance() = default;

    bool RigInstance::initialize( const shared_ptr<const RigAsset>& asset, const Skeleton& skeleton, const IRigSocketResolver* pOwnSockets, string_view label )
    {
        shutdown();
        if ( asset == nullptr )
            return false;

        _listTargetDef = asset->getTargets();
        _listTargetValue.assign( _listTargetDef.size(), RigTargetValue{} );
        _listTargetAnchor.assign( _listTargetDef.size(), TargetAnchor{} );
        _listTargetOffset.assign( _listTargetDef.size(), BoneTransform{} );
        _listContact.assign( _listTargetDef.size(), ContactState{} );
        vector<float4x4> listReferenceModel;
        {
            Pose reference;
            reference.setToReference( skeleton );
            reference.computeModelSpace( skeleton.getParentIndices(), listReferenceModel );
        }
        bool bOk = true;
        for ( size_t targetIndex = 0; targetIndex < _listTargetDef.size(); ++targetIndex )
        {
            const RigTargetDef& target = _listTargetDef[targetIndex];
            if ( target.isExternal() )
                continue;
            if ( target._space.empty() == false )
            {
                SW_LOG_ERROR_ID( "RigInstance.RigTargetUsesSpace", "Rig '%#': target '%#' uses 'space' but is on this skeletalMesh - 'space' is only for other skeletalMeshes and objects", label, target._name.c_str() );
                bOk = false;
                continue;
            }
            hashed_string boneName = target._bone;
            BoneTransform offset   = target._offset;
            if ( target._kind == RigTargetKind::Socket )
            {
                BoneTransform         socketLocal{};
                const RigSocketLookup lookup = ( pOwnSockets != nullptr ) ? pOwnSockets->findSocket( target._socket, boneName, socketLocal ) : RigSocketLookup::Missing;
                if ( lookup == RigSocketLookup::OtherUnit )
                    continue; // 해석된 외형에 있는 다른 유닛의 소켓이다. 호스트가 값을 넣는다.
                if ( lookup == RigSocketLookup::Missing )
                {
                    SW_LOG_ERROR_ID( "RigInstance.RigTargetNamesUnknown", "Rig '%#': target '%#' names unknown socket '%#'", label, target._name.c_str(), target._socket.c_str() );
                    bOk = false;
                    continue;
                }
                // 데이터 오프셋은 소켓 공간에서 먼저 적용된다(행 벡터: 오프셋 × 소켓 로컬).
                offset = BoneTransform::makeFromMatrix( target._offset.toMatrix() * socketLocal.toMatrix() );
            }
            if ( boneName.empty() && target._kind == RigTargetKind::Socket )
            {
                // 부모가 빈 소켓은 유닛 루트(모델 원점) 기준이다.
                _listTargetAnchor[targetIndex] = TargetAnchor{ TargetAnchorKind::ModelOrigin, 0 };
                _listTargetOffset[targetIndex] = offset;
                continue;
            }
            const optional<uint32> boneIndex = skeleton.findBoneIndex( boneName );
            if ( boneIndex.has_value() == false )
            {
                SW_LOG_ERROR_ID( "RigInstance.RigTargetNamesUnknown2", "Rig '%#': target '%#' names unknown bone '%#'", label, target._name.c_str(), boneName.c_str() );
                bOk = false;
                continue;
            }
            _listTargetAnchor[targetIndex] = TargetAnchor{ TargetAnchorKind::Bone, *boneIndex };
            _listTargetOffset[targetIndex] = offset;
            // 첫 평가 전의 광선 원점은 레퍼런스 포즈다.
            _listContact[targetIndex]._originModel = listReferenceModel[*boneIndex].getTranslation();
        }

        _space._bPlanar = asset->isPlanar() ? SW_TRUE : SW_FALSE;
        _asset          = SharedAssetRef<RigAsset>{ asset }; // 노드 묶기가 대상 이름을 찾는다
        RigBindContext bindContext{};
        bindContext._pSkeleton = &skeleton;
        bindContext._pInstance = this;
        bindContext._label     = label;
        for ( const unique_ptr<RigNode>& prototype : asset->getNodes() )
        {
            unique_ptr<RigNode> node = prototype->clone();
            if ( node->bind( bindContext ) == false )
            {
                SW_LOG_ERROR_ID( "RigInstance.RigNodeCouldNot", "Rig '%#': node '%#' (%#) could not be bound", label, node->getName().c_str(), node->getTypeName().c_str() );
                bOk = false;
                continue;
            }
            vector<uint32> listWritten;
            node->collectWrittenBones( listWritten );
            _listNodeWrittenBone.push_back( std::move( listWritten ) );
            _listNodeLODFade.push_back( AnimationLODFade{} );
            _listNode.push_back( std::move( node ) );
        }
        if ( bOk == false )
        {
            shutdown();
            return false;
        }
        return true;
    }

    void RigInstance::shutdown()
    {
        _asset.reset();
        _listTargetDef.clear();
        _listTargetValue.clear();
        _listTargetAnchor.clear();
        _listTargetOffset.clear();
        _listContact.clear();
        _listNode.clear();
        _listNodeWrittenBone.clear();
        _listNodeLODFade.clear();
        _listMorphWeight.clear();
        _pendingDeltaSeconds = 0.0f;
    }

    void RigInstance::collectBoundBones( vector<uint32>& inoutListBone ) const
    {
        for ( const TargetAnchor& anchor : _listTargetAnchor )
        {
            if ( anchor._kind == TargetAnchorKind::Bone )
                inoutListBone.push_back( anchor._bone );
        }
        for ( const vector<uint32>& listWritten : _listNodeWrittenBone )
        {
            inoutListBone.insert( inoutListBone.end(), listWritten.begin(), listWritten.end() );
        }
    }

    optional<uint32> RigInstance::findTargetIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&RigTargetDef::_name, uint32>( _listTargetDef, name );
    }

    void RigInstance::setExternalTarget( uint32 targetIndex, const RigTargetValue& value )
    {
        if ( targetIndex < _listTargetValue.size() )
            _listTargetValue[targetIndex] = value;
    }

    bool RigInstance::tryGetOwnTargetBinding( uint32 targetIndex, optional<uint32>& outBone, BoneTransform& outCombinedOffset ) const
    {
        if ( targetIndex >= _listTargetDef.size() )
            return false;
        const TargetAnchor& anchor = _listTargetAnchor[targetIndex];
        if ( anchor._kind == TargetAnchorKind::External )
            return false;
        outBone           = anchor._kind == TargetAnchorKind::Bone ? optional<uint32>( anchor._bone ) : nullopt;
        outCombinedOffset = _listTargetOffset[targetIndex];
        return true;
    }

    bool RigInstance::resolveTarget( uint32 targetIndex, RigPoseBuffer& pose, float3& outPosition, quaternion& outRotation ) const
    {
        if ( targetIndex >= _listTargetDef.size() )
            return false;
        const TargetAnchor& anchor = _listTargetAnchor[targetIndex];
        if ( anchor._kind == TargetAnchorKind::ModelOrigin )
        {
            outPosition = _listTargetOffset[targetIndex]._translation;
            outRotation = _listTargetOffset[targetIndex]._rotation;
            return true;
        }
        if ( _listTargetDef[targetIndex]._kind == RigTargetKind::Trace )
        {
            const ContactState& contact = _listContact[targetIndex];
            if ( contact._weight <= 0.0f )
                return false;
            outPosition = contact._hitModel + contact._normalModel * _listTargetDef[targetIndex]._trace._surfaceOffset;
            outRotation = ( quaternion::fromToRotation( float3::UnitY, contact._normalModel ) * _listTargetOffset[targetIndex]._rotation ).normalize();
            return true;
        }
        if ( anchor._kind == TargetAnchorKind::Bone )
        {
            const BoneTransform& offset = _listTargetOffset[targetIndex];
            composeOnBone( pose, anchor._bone, offset._translation, offset._rotation, true, outPosition, outRotation );
            return true;
        }
        const RigTargetValue& value = _listTargetValue[targetIndex];
        if ( value._bValid == SW_FALSE )
            return false;
        if ( value._relativeBone.has_value() && *value._relativeBone < pose.getBoneCount() )
        {
            composeOnBone( pose, *value._relativeBone, value._position, value._rotation, false, outPosition, outRotation );
            return true;
        }
        outPosition = value._position;
        outRotation = value._rotation;
        return true;
    }

    float32 RigInstance::getTargetWeight( uint32 targetIndex ) const
    {
        if ( targetIndex >= _listTargetDef.size() || _listTargetDef[targetIndex]._kind != RigTargetKind::Trace )
            return 1.0f;
        return _listContact[targetIndex]._weight;
    }

    void RigInstance::traceContacts( const RigPrepareContext& context )
    {
        const float4x4 modelFromWorld = context._worldFromModel.inverse();
        for ( size_t targetIndex = 0; targetIndex < _listTargetDef.size(); ++targetIndex )
        {
            const RigTargetDef& def = _listTargetDef[targetIndex];
            if ( def._kind != RigTargetKind::Trace )
                continue;
            ContactState& contact = _listContact[targetIndex];
            RigGroundHit  hit{};
            const float3  origin    = float3::transform( contact._originModel, context._worldFromModel );
            const float3  direction = float3::transformVector( def._trace._direction, context._worldFromModel ).normalize();
            bool          bHit      = context._pGroundQuery != nullptr && context._pGroundQuery->raycastGround( origin, direction, def._trace._distance, hit );
            if ( bHit && hit._normal.getLengthSquared() <= MathUtil::kEpsilon )
            {
                // 법선 없는 답을 위쪽으로 대신하지 않는다 — 닿지 않은 것으로 놓는다.
                SW_LOG_ERROR_ONCE_ID( "Rig.GroundNormalMissing", "Rig contact query hit at (%#, %#, %#) without a normal - the contact does not hold there", hit._position._x, hit._position._y,
                                      hit._position._z );
                bHit = false;
            }
            if ( bHit )
            {
                contact._hitModel    = float3::transform( hit._position, modelFromWorld );
                contact._normalModel = float3::transformVector( hit._normal, modelFromWorld ).normalize();
            }
            const float32 goal = bHit ? 1.0f : 0.0f;
            contact._weight    = def._trace._blendSpeed > 0.0f ? MathUtil::moveToward( contact._weight, goal, def._trace._blendSpeed * MathUtil::max( context._deltaSeconds, 0.0f ) ) : goal;
        }
    }

    void RigInstance::setSlotWeight( const hashed_string& slotName, float32 weight )
    {
        for ( SlotWeight& slot : _listSlotWeight )
        {
            if ( slot._name == slotName )
            {
                slot._weight = weight;
                return;
            }
        }
        _listSlotWeight.push_back( SlotWeight{ slotName, weight } );
    }

    void RigInstance::clearSlotWeight( const hashed_string& slotName )
    {
        for ( size_t index = 0; index < _listSlotWeight.size(); ++index )
        {
            if ( _listSlotWeight[index]._name == slotName )
            {
                _listSlotWeight.erase( _listSlotWeight.begin() + static_cast<ptrdiff_t>( index ) );
                return;
            }
        }
    }

    float32 RigInstance::getSlotWeight( const hashed_string& slotName ) const
    {
        for ( const SlotWeight& slot : _listSlotWeight )
        {
            if ( slot._name == slotName )
                return slot._weight;
        }
        return 1.0f;
    }

    float32 RigInstance::computeNodeWeightWithCurve( uint32 nodeIndex, float32 curveFactor ) const
    {
        const RigNode& node = *_listNode[nodeIndex];
        if ( node.isEnabled() == false )
            return 0.0f;
        float32 weight = node.getWeight();
        if ( node.getWeightCurve().empty() == false )
            weight *= curveFactor;
        if ( node.getWeightSlot().empty() == false )
            weight *= getSlotWeight( node.getWeightSlot() );
        weight *= _listNodeLODFade[nodeIndex]._weight;
        return MathUtil::saturate( weight );
    }

    float32 RigInstance::computeNodeWeight( uint32 nodeIndex ) const
    {
        const hashed_string& curve       = _listNode[nodeIndex]->getWeightCurve();
        float32              curveFactor = 1.0f;
        if ( curve.empty() == false )
            curveFactor = ( _pCurveSource != nullptr ) ? _pCurveSource->getCurveValue( curve ) : 0.0f;
        return computeNodeWeightWithCurve( nodeIndex, curveFactor );
    }

    bool RigInstance::canWritePose() const
    {
        if ( isInitialized() == false )
            return false;
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _listNode.size() ); ++nodeIndex )
        {
            // 커브 값은 아직 모른다 — 커브 출처가 있으면 1 로 보고, 없으면 평가가 0 으로 읽는 대로 0 이다.
            const bool    bCurveUnreadable = _listNode[nodeIndex]->getWeightCurve().empty() == false && _pCurveSource == nullptr;
            const float32 weight           = computeNodeWeightWithCurve( nodeIndex, bCurveUnreadable ? 0.0f : 1.0f );
            if ( weight > 0.0f )
                return true;
        }
        return false;
    }

    RigNode* RigInstance::findNode( const hashed_string& name ) const
    {
        for ( const unique_ptr<RigNode>& node : _listNode )
        {
            if ( node->getName() == name )
                return node.get();
        }
        return nullptr;
    }

    bool RigInstance::setNodeControl( const hashed_string& nodeName, const hashed_string& control, float32 value ) const
    {
        RigNode* pNode = findNode( nodeName );
        return pNode != nullptr && pNode->setControl( control, value );
    }

    bool RigInstance::getNodeOutputValue( const hashed_string& nodeName, const hashed_string& output, float32& outValue ) const
    {
        const RigNode* pNode = findNode( nodeName );
        return pNode != nullptr && pNode->getOutputValue( output, outValue );
    }

    void RigInstance::addMorphWeight( const hashed_string& name, float32 weight )
    {
        for ( RigMorphWeight& morph : _listMorphWeight )
        {
            if ( morph._name == name )
            {
                morph._weight += weight;
                return;
            }
        }
        _listMorphWeight.push_back( RigMorphWeight{ name, weight } );
    }

    void RigInstance::prepare( const RigPrepareContext& context )
    {
        _pendingDeltaSeconds += MathUtil::max( context._deltaSeconds, 0.0f );
        _worldGravity = context._worldGravity;
        _bodyInput.beginFrame();
        traceContacts( context );
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _listNode.size() ); ++nodeIndex )
        {
            RigNode&          node    = *_listNode[nodeIndex];
            AnimationLODFade& fade    = _listNodeLODFade[nodeIndex];
            const bool        bWasOff = fade.isOff();
            fade.update( context._lodState.isNodeOn( node.getMaxLODGrade() ), context._deltaSeconds, context._lodState._nodeFadeSeconds );
            if ( fade.isOff() )
            {
                if ( bWasOff == false )
                    node.reset(); // 다 꺼진 순간 상태를 버린다 — 다시 켤 때 애니메이션 포즈에서 가중치 0 부터 시작한다
                continue;
            }
            node.prepare( context );
        }
    }

    void RigInstance::evaluate( Pose& inoutLocalPose, const vector<int32>& listParent, const float4x4& worldFromModel )
    {
        if ( isInitialized() == false )
            return;
        for ( RigMorphWeight& morph : _listMorphWeight )
        {
            morph._weight = 0.0f; // 이름 목록은 유지한다. 프레임마다 다시 할당하지 않게 하려는 것이다.
        }
        // 평가할 노드가 없으면 포즈를 건드리지 않는다 — 호스트가 `canWritePose` 로 읽기만 하는 작업이라 선언했을 수 있다(그 선언을 평가가 깨지 않게 같은 판정을 쓴다).
        if ( canWritePose() == false )
        {
            _pendingDeltaSeconds = 0.0f;
            return;
        }
        _pose.initialize( inoutLocalPose, listParent );
        // 접촉 광선은 다음 준비 단계에서 이 애니메이션 포즈(노드 앞)의 본 자리에서 쏜다.
        for ( size_t targetIndex = 0; targetIndex < _listTargetDef.size(); ++targetIndex )
        {
            if ( _listTargetDef[targetIndex]._kind == RigTargetKind::Trace && _listTargetAnchor[targetIndex]._kind == TargetAnchorKind::Bone )
                _listContact[targetIndex]._originModel = _pose.getModelPosition( _listTargetAnchor[targetIndex]._bone );
        }

        RigEvaluateContext context{};
        context._pPose          = &_pose;
        context._pInstance      = this;
        context._worldFromModel = worldFromModel;
        context._modelFromWorld = worldFromModel.inverse();
        context._pSpace         = &_space;
        context._deltaSeconds   = _pendingDeltaSeconds;
        context._worldGravity   = _worldGravity;
        for ( uint32 nodeIndex = 0; nodeIndex < static_cast<uint32>( _listNode.size() ); ++nodeIndex )
        {
            const float32 weight = computeNodeWeight( nodeIndex ); // LOD 로 꺼진 노드는 0 이다
            if ( weight <= 0.0f )
                continue;
            const vector<uint32>& listWritten = _listNodeWrittenBone[nodeIndex];
            const bool            bBlend      = weight < 1.0f;
            if ( bBlend )
            {
                _listBlendScratch.resize( listWritten.size() );
                for ( size_t index = 0; index < listWritten.size(); ++index )
                {
                    _listBlendScratch[index] = _pose.getLocal( listWritten[index] );
                }
            }
            context._nodeWeight = weight;
            _listNode[nodeIndex]->evaluate( context );
            if ( bBlend )
            {
                // 노드 앞 포즈와 섞는다. 로컬에서 섞으므로 쓰지 않은 자손은 그대로 따라온다.
                for ( size_t index = 0; index < listWritten.size(); ++index )
                {
                    _pose.setLocal( listWritten[index], BoneTransform::blend( _listBlendScratch[index], _pose.getLocal( listWritten[index] ), weight ) );
                }
            }
        }
        _pose.writeTo( inoutLocalPose );
        _pendingDeltaSeconds = 0.0f;
        _evaluationCount.add();
    }

    void RigInstance::applyWorldOffset( const float3& delta )
    {
        for ( const unique_ptr<RigNode>& node : _listNode )
        {
            node->applyWorldOffset( delta );
        }
    }

    void RigInstance::reset()
    {
        for ( const unique_ptr<RigNode>& node : _listNode )
        {
            node->reset();
        }
    }
} // namespace sw
