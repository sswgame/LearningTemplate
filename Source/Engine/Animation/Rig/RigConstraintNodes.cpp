#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigIKNodes.h"
#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 이 파일의 노드가 함께 쓰는 변환 도우미입니다. */
        struct RigConstraintNodesInternal
        {
            /** @brief 회전과 이동 한 세트입니다(본 기준 상대 변환과 출력 기억). */
            struct RigidTransform
            {
                float3     _position{};
                quaternion _rotation{};

                /** @brief @p child 를 @p parent 기준으로 봅니다(스케일 없이). */
                RigidTransform makeRelative( const RigidTransform& child ) const
                {
                    const quaternion inverse = _rotation.inverse();
                    return RigidTransform{ float3::transform( child._position - _position, inverse ), ( inverse * child._rotation ).normalize() };
                }

                /** @brief 상대 변환을 @p parent 위에 적용합니다. */
                RigidTransform compose( const RigidTransform& relative ) const
                {
                    return RigidTransform{ _position + float3::transform( relative._position, _rotation ), ( _rotation * relative._rotation ).normalize() };
                }
            };

            static RigidTransform readBone( RigPoseBuffer& pose, uint32 bone ) { return RigidTransform{ pose.getModelPosition( bone ), pose.getModelRotation( bone ) }; }
        };

        /**
         * @brief 변환 복사, 위치 제약, 회전 제약입니다. 키는 `bone`, `target`, `maintain_offset`(처음 평가 때의 상대 위치를 유지),
         *        `CopyTransform` 에서만 `position` 과 `rotation`(기본은 둘 다 true)입니다.
         */
        class RigCopyTransformNode final : public RigNode
        {
        public:
            enum class Mode : uint8
            {
                CopyTransform = 0,
                Position,
                Rotation,
            };

            /** @brief 종류를 정합니다(만들 때 한 번). 위치 제약은 이동만, 회전 제약은 회전만 씁니다. */
            void setMode( Mode mode )
            {
                _mode      = mode;
                _bPosition = ( mode != Mode::Rotation ) ? SW_TRUE : SW_FALSE;
                _bRotation = ( mode != Mode::Position ) ? SW_TRUE : SW_FALSE;
            }

            unique_ptr<RigNode> clone() const override
            {
                unique_ptr<RigCopyTransformNode> node = make_unique<RigCopyTransformNode>( *this );
                node->_bCaptured                      = SW_FALSE;
                return node;
            }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                // 위치 · 회전 고르기는 변환 복사만 받는다 — 위치 · 회전 제약은 공통 칸만 읽는다(그 키를 적으면 모르는 키다).
                if ( _mode != Mode::CopyTransform )
                {
                    auto [params, bOk]                           = reader.readProperties<RigConstraintParams>();
                    static_cast<RigConstraintParams&>( _params ) = params;
                    return bOk;
                }
                auto [params, bOk] = reader.readProperties<RigCopyTransformParams>();
                _params            = params;
                if ( bOk == false )
                    return false;
                _bPosition = _params._bPosition ? SW_TRUE : SW_FALSE;
                _bRotation = _params._bRotation ? SW_TRUE : SW_FALSE;
                return true;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.findBone( _params._bone, _bone ) && context.findTarget( _params._target, _target ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&                             pose = *context._pPose;
                RigConstraintNodesInternal::RigidTransform target{};
                if ( context._pInstance->resolveTarget( _target, pose, target._position, target._rotation ) == false )
                    return;
                if ( _params._bMaintainOffset && _bCaptured == SW_FALSE )
                {
                    _offset    = target.makeRelative( RigConstraintNodesInternal::readBone( pose, _bone ) );
                    _bCaptured = SW_TRUE;
                }
                const RigConstraintNodesInternal::RigidTransform desired =
                    _params._bMaintainOffset ? target.compose( _offset ) : target;
                if ( _bRotation == SW_TRUE )
                    pose.setModelRotation( _bone, desired._rotation );
                if ( _bPosition == SW_TRUE )
                    pose.setModelPosition( _bone, desired._position );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }
            void reset() override { _bCaptured = SW_FALSE; }

        private:
            RigCopyTransformParams                     _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            RigConstraintNodesInternal::RigidTransform _offset{};
            uint32                                     _bone{ 0 };
            uint32                                     _target{ 0 };
            Mode                                       _mode{ Mode::CopyTransform };
            uint8                                      _bPosition{ SW_TRUE };
            uint8                                      _bRotation{ SW_TRUE };
            uint8                                      _bCaptured{ SW_FALSE };
        };

        /**
         * @brief 부모 바꾸기(공간 전환)입니다. 키는 `bone`, `parents`(대상 이름들), `initial`(처음 부모 번호), `settle`(바꾼 뒤 새 부모 위치로
         *        옮겨 가는 시간이며, 0 이면 오프셋을 끝까지 유지)입니다. 조절 `parent` 는 부모 번호입니다.
         * @details 바꾸는 순간 지난 프레임의 출력 위치를 새 부모 기준으로 다시 측정해서 그대로 시작한다(튀지 않는다). `settle` 동안 그 오프셋을
         *          단위로 부드럽게 줄여서 본이 새 부모(소켓) 위치에 자리 잡는다. 무기를 손에서 등으로 옮기는 경우가 그렇다. 처음 평가는 첫 부모 기준으로 현재 위치를 측정한다.
         */
        class RigParentSwitchNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override
            {
                unique_ptr<RigParentSwitchNode> node = make_unique<RigParentSwitchNode>( *this );
                node->reset();
                return node;
            }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bRead] = reader.readProperties<RigParentSwitchParams>();
                _params              = params;
                const bool bOk       = bRead && reader.readNameList( "parents", Requirement::Required, _listParentName );
                if ( bOk && _params._initial >= _listParentName.size() )
                {
                    reader.fail( "'initial' is out of range of 'parents'" );
                    return false;
                }
                _activeParent = _params._initial;
                return bOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._bone, _bone ) == false )
                    return false;
                _listParent.clear();
                for ( const hashed_string& name : _listParentName )
                {
                    uint32 target = 0;
                    if ( context.findTarget( name, target ) == false )
                        return false;
                    _listParent.push_back( target );
                }
                return true;
            }

            bool applyControl( const hashed_string& control, float32 value ) override
            {
                // 범위는 실수로 먼저 본다 — 2^32 이상을 uint32 로 바꾸면 UB 다.
                const bool bParentInRange = 0.0f <= value && value < static_cast<float32>( _listParent.size() );
                if ( control != hashed_string( "parent" ) || bParentInRange == false )
                    return false;
                const uint32 parent = static_cast<uint32>( value );
                if ( parent != _activeParent )
                {
                    _activeParent   = parent;
                    _bSwitchPending = SW_TRUE;
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&                             pose = *context._pPose;
                RigConstraintNodesInternal::RigidTransform parent{};
                if ( context._pInstance->resolveTarget( _listParent[_activeParent], pose, parent._position, parent._rotation ) == false )
                    return;
                if ( _bCaptured == SW_FALSE || _bSwitchPending == SW_TRUE )
                {
                    // 처음이면 현재(애니메이션) 위치를, 바꿈이면 지난 출력 위치를 새 부모 기준으로 측정한다.
                    const RigConstraintNodesInternal::RigidTransform from = _bCaptured == SW_TRUE ? _lastOutput : RigConstraintNodesInternal::readBone( pose, _bone );
                    _offset                                               = parent.makeRelative( from );
                    _settleElapsed                                        = 0.0f;
                    _bCaptured                                            = SW_TRUE;
                    _bSwitchPending                                       = SW_FALSE;
                }
                RigConstraintNodesInternal::RigidTransform relative = _offset;
                if ( _params._settleTime > Duration::zero() )
                {
                    const float32 settleSeconds = _params._settleTime.toSecondsFloat32(); // 누적기가 float 라 분모만 초로 바꾼다
                    _settleElapsed              = MathUtil::min( _settleElapsed + context._deltaSeconds, settleSeconds );
                    const float32 ratio         = _settleElapsed / settleSeconds;
                    const float32 eased         = ratio * ratio * ( 3.0f - 2.0f * ratio );
                    relative._position          = float3::lerp( _offset._position, float3::Zero, eased );
                    relative._rotation          = quaternion::slerp( _offset._rotation, quaternion::Identity, eased );
                }
                _lastOutput = parent.compose( relative );
                pose.setModelRotation( _bone, _lastOutput._rotation );
                pose.setModelPosition( _bone, _lastOutput._position );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

            void reset() override
            {
                _bCaptured      = SW_FALSE;
                _bSwitchPending = SW_FALSE;
                _settleElapsed  = 0.0f;
            }

        private:
            RigParentSwitchParams                      _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            vector<hashed_string>                      _listParentName{};
            vector<uint32>                             _listParent{};
            RigConstraintNodesInternal::RigidTransform _offset{};
            RigConstraintNodesInternal::RigidTransform _lastOutput{};
            float32                                    _settleElapsed{ 0.0f };
            uint32                                     _bone{ 0 };
            uint32                                     _activeParent{ 0 };
            uint8                                      _bCaptured{ SW_FALSE };
            uint8                                      _bSwitchPending{ SW_FALSE };
        };

        /** @brief 거리 제한입니다. 키는 `bone`, `target`, `min`, `max` 이며, 본을 대상에서 [min, max] 거리 안으로 옮깁니다. */
        class RigDistanceNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigDistanceNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                const auto [params, bOk] = reader.readProperties<RigDistanceParams>(); // 음수 아님은 PROPERTY( Min ) 가 본다
                _params                  = params;
                if ( bOk && _params._max < _params._min )
                {
                    reader.fail( "'min' must not be above 'max'" );
                    return false;
                }
                return bOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.findBone( _params._bone, _bone ) && context.findTarget( _params._target, _target ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                float3         targetPosition{};
                quaternion     targetRotation{};
                if ( context._pInstance->resolveTarget( _target, pose, targetPosition, targetRotation ) == false )
                    return;
                const float3  offset   = pose.getModelPosition( _bone ) - targetPosition;
                const float32 distance = offset.getLength();
                if ( distance < MathUtil::kEpsilon )
                    return;
                const float32 clamped = MathUtil::clamp( distance, _params._min, _params._max );
                if ( clamped != distance )
                    pose.setModelPosition( _bone, targetPosition + offset * ( clamped / distance ) );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigDistanceParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            uint32            _bone{ 0 };
            uint32            _target{ 0 };
        };

        /** @brief 회전 범위 제한입니다. 키는 `bone`, `min_degrees`, `max_degrees`([피치, 요, 롤], 레퍼런스 로컬 회전 기준)입니다. */
        class RigLimitRotationNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigLimitRotationNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk] = reader.readProperties<RigLimitRotationParams>();
                _params            = params;
                // 축마다 [min, max] 로 자른다 — 거꾸로 적은 축은 MathUtil::clamp 가 한쪽 끝으로 붙여 본이 그 각에 굳는다.
                const float3 low            = _params._min.radians();
                const float3 high           = _params._max.radians();
                const bool   bInvertedRange = high._x < low._x || high._y < low._y || high._z < low._z;
                if ( bOk && bInvertedRange )
                {
                    reader.fail( "'min_degrees' must not be above 'max_degrees' on any axis" );
                    return false;
                }
                return bOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._bone, _bone ) == false )
                    return false;
                _reference = context._pSkeleton->getBone( _bone )._referencePose._rotation;
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&   pose  = *context._pPose;
                const quaternion delta = ( _reference.inverse() * pose.getLocalRotation( _bone ) ).normalize();
                const float3     euler = delta.getEulerAngles();
                const float3     low   = _params._min.radians();
                const float3     high  = _params._max.radians();
                const float3     clamped{ MathUtil::clamp( euler._x, low._x, high._x ), MathUtil::clamp( euler._y, low._y, high._y ), MathUtil::clamp( euler._z, low._z, high._z ) };
                if ( clamped == euler )
                    return;
                pose.setLocalRotation( _bone, ( _reference * quaternion::makeFromYawPitchRoll( clamped ) ).normalize() );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigLimitRotationParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            quaternion             _reference{};
            uint32                 _bone{ 0 };
        };

        /**
         * @brief 트위스트 분배(팔뚝 비틀림)입니다. 키는 `source`(손), `axis`(본 로컬 비틀림 축, 기본 +Y), `bones`(`[{ "bone", "weight" }]`)입니다.
         * @details 소스 본의 레퍼런스 기준 비틀림 각 θ 를 나눠 준다. 비틀림 본 b 는 로컬에 θ × weight 를 더 돌리고, 그 본이 소스의 조상이면
         *          소스에서 그만큼 뺀다(손이 두 번 돌지 않게 하려는 것이다). 손목을 돌릴 때 팔뚝이 사탕 포장지처럼 꼬이지 않는다.
         */
        class RigTwistDistributionNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigTwistDistributionNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]     = reader.readProperties<RigTwistDistributionParams>();
                _params                = params;
                _axis                  = _params._axis.normalize();
                const RigXMLList bones = reader.readArray( "bones", Requirement::Required );
                for ( size_t index = 0; bOk && bones.isValid() && index < bones.size(); ++index )
                {
                    RigXMLReader entryReader( bones.at( index ), reader.getIssues() );
                    auto [entryParams, bEntryRead] = entryReader.readProperties<RigBoneWeightParams>();
                    bOk                            = entryReader.finish() && bEntryRead;
                    TwistBone entry{};
                    entry._name   = entryParams._bone;
                    entry._weight = entryParams._weight;
                    _listTwist.push_back( entry );
                }
                const bool bTwistMissing = _listTwist.empty() || _axis.getLengthSquared() < 0.5f;
                if ( bOk && bTwistMissing )
                {
                    reader.fail( "'bones' must not be empty and 'axis' must not be zero" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._source, _source ) == false )
                    return false;
                _sourceReference = context._pSkeleton->getBone( _source )._referencePose._rotation;
                _ancestorWeight  = 0.0f;
                for ( TwistBone& entry : _listTwist )
                {
                    if ( context.findBone( entry._name, entry._bone ) == false )
                        return false;
                    int32 current = context._pSkeleton->getBone( _source )._parentIndex;
                    while ( current >= 0 && static_cast<uint32>( current ) != entry._bone )
                    {
                        current = context._pSkeleton->getBone( static_cast<uint32>( current ) )._parentIndex;
                    }
                    entry._bAncestor = current >= 0 ? SW_TRUE : SW_FALSE;
                    if ( entry._bAncestor == SW_TRUE )
                        _ancestorWeight += entry._weight;
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&   pose  = *context._pPose;
                const quaternion delta = ( _sourceReference.inverse() * pose.getLocalRotation( _source ) ).normalize();
                quaternion       swing{};
                quaternion       twist{};
                delta.toSwingTwist( _axis, swing, twist );
                const float32 angle = twist.getTwistAngle( _axis );
                for ( const TwistBone& entry : _listTwist )
                {
                    const quaternion share = quaternion::makeFromAxisAngle( _axis, angle * entry._weight );
                    pose.setLocalRotation( entry._bone, ( pose.getLocalRotation( entry._bone ) * share ).normalize() );
                }
                // 조상이 더 돈 만큼 소스의 로컬 앞(부모 쪽)에서 되돌린다. 손의 모델 방향이 그대로 남는다.
                const quaternion ancestorShare = quaternion::makeFromAxisAngle( _axis, -angle * _ancestorWeight );
                pose.setLocalRotation( _source, ( ancestorShare * pose.getLocalRotation( _source ) ).normalize() );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                for ( const TwistBone& entry : _listTwist )
                {
                    inoutListBone.push_back( entry._bone );
                }
                inoutListBone.push_back( _source );
            }

        private:
            RigTwistDistributionParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            struct TwistBone
            {
                hashed_string _name{};
                float32       _weight{ 0.5f };
                uint32        _bone{ 0 };
                uint8         _bAncestor{ SW_FALSE };
            };

            vector<TwistBone> _listTwist{};
            quaternion        _sourceReference{};
            float3            _axis{ 0.0f, 1.0f, 0.0f };
            float32           _ancestorWeight{ 0.0f };
            uint32            _source{ 0 };
        };

        /**
         * @brief 본 스케일입니다. 키는 `bone`, `scale`(로컬 스케일에 곱할 [x, y, z], 기본 0)입니다.
         * @details 스케일 0 은 그 본과 자손에 스킨된 정점을 본 원점으로 모아 숨긴다. 1인칭에서 머리만 숨기는 데 쓴다(언리얼 HideBoneByName 과 같은 방식).
         *          `weight_slot` 으로 켜고 끄면 가중치 섞기가 스케일을 1 에서 목표까지 보간한다.
         */
        class RigScaleBoneNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigScaleBoneNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                const auto [params, bOk]  = reader.readProperties<RigScaleBoneParams>();
                _params                   = params;
                const bool bNegativeScale = _params._scale._x < 0.0f || _params._scale._y < 0.0f || _params._scale._z < 0.0f;
                if ( bOk && bNegativeScale )
                {
                    reader.fail( "'scale' must not be negative" );
                    return false;
                }
                return bOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.findBone( _params._bone, _bone ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose  = *context._pPose;
                BoneTransform  local = pose.getLocal( _bone );
                local._scale         = float3::multiply( local._scale, _params._scale );
                pose.setLocal( _bone, local );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigScaleBoneParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            uint32             _bone{ 0 };
        };

        struct RigConstraintNodesFactory
        {
            static unique_ptr<RigNode> createCopyTransform() { return createCopy( RigCopyTransformNode::Mode::CopyTransform ); }
            static unique_ptr<RigNode> createPosition() { return createCopy( RigCopyTransformNode::Mode::Position ); }
            static unique_ptr<RigNode> createRotation() { return createCopy( RigCopyTransformNode::Mode::Rotation ); }
            static unique_ptr<RigNode> createCopy( RigCopyTransformNode::Mode mode )
            {
                unique_ptr<RigCopyTransformNode> node = make_unique<RigCopyTransformNode>();
                node->setMode( mode );
                return node;
            }
            static unique_ptr<RigNode> createParentSwitch() { return make_unique<RigParentSwitchNode>(); }
            static unique_ptr<RigNode> createDistance() { return make_unique<RigDistanceNode>(); }
            static unique_ptr<RigNode> createLimitRotation() { return make_unique<RigLimitRotationNode>(); }
            static unique_ptr<RigNode> createTwistDistribution() { return make_unique<RigTwistDistributionNode>(); }
            static unique_ptr<RigNode> createScaleBone() { return make_unique<RigScaleBoneNode>(); }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool RigConstraintNodes::registerNodes( RigNodeRegistrySubsystem& registry )
    {
        static constexpr RigNodeType kArrType[] = {
            {    "CopyTransform",     &RigConstraintNodesFactory::createCopyTransform},
            {         "Position",          &RigConstraintNodesFactory::createPosition},
            {         "Rotation",          &RigConstraintNodesFactory::createRotation},
            {     "ParentSwitch",      &RigConstraintNodesFactory::createParentSwitch},
            {         "Distance",          &RigConstraintNodesFactory::createDistance},
            {    "LimitRotation",     &RigConstraintNodesFactory::createLimitRotation},
            {"TwistDistribution", &RigConstraintNodesFactory::createTwistDistribution},
            {        "ScaleBone",         &RigConstraintNodesFactory::createScaleBone},
        };
        return registry.registerNodes( kArrType );
    }
} // namespace sw
