#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 위치 · 회전 제약(`Position` · `Rotation`)의 칸입니다. */
    REFLECT()
    struct RigConstraintParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "maintain_offset" )
        bool _bMaintainOffset{ false };
    };

    /** @brief 변환 복사(`CopyTransform`)의 칸입니다. 위치 · 회전을 고를 수 있다. */
    REFLECT()
    struct RigCopyTransformParams : public RigConstraintParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "position" )
        bool _bPosition{ true };
        PROPERTY( Name = "rotation" )
        bool _bRotation{ true };
    };

    /** @brief 부모 바꾸기(`ParentSwitch`)의 칸입니다. */
    REFLECT()
    struct RigParentSwitchParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "initial" )
        uint32 _initial{ 0 };
        PROPERTY( Name = "settle", Min = 0.0, Units = s )
        Duration _settleTime{};
        PROPERTY( ChildElement, NonEmpty, Name = "parents" )
        vector<hashed_string> _listParent{};
    };

    /** @brief 거리 제한(`Distance`)의 칸입니다. `min <= max` 는 노드가 본다. */
    REFLECT()
    struct RigDistanceParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "target", Required )
        hashed_string _target{};
        PROPERTY( Name = "min", Min = 0.0, Units = m )
        float32 _min{ 0.0f };
        PROPERTY( Name = "max", Required, Min = 0.0, Units = m )
        float32 _max{ 1.0f };
    };

    /** @brief 회전 범위 제한(`LimitRotation`)의 칸입니다. 각은 [피치, 요, 롤] 도 단위다. */
    REFLECT()
    struct RigLimitRotationParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "min_degrees", Required )
        EulerAngles _min{};
        PROPERTY( Name = "max_degrees", Required )
        EulerAngles _max{};
    };

    /** @brief 본과 몫 한 쌍(`<item bone weight>`)입니다 — 트위스트 분배가 쓴다. */
    REFLECT()
    struct RigBoneWeightParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "weight", Required )
        float32 _weight{ 0.0f };
    };

    /** @brief 트위스트 분배(`TwistDistribution`)의 칸입니다. */
    REFLECT()
    struct RigTwistDistributionParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "source", Required )
        hashed_string _source{};
        PROPERTY( Name = "axis" )
        float3 _axis{ 0.0f, 1.0f, 0.0f };
        PROPERTY( NonEmpty, Name = "bones" )
        vector<RigBoneWeightParams> _listBone{};
    };

    /** @brief 본 스케일(`ScaleBone`)의 칸입니다. 성분이 음수가 아닌지는 노드가 본다. */
    REFLECT()
    struct RigScaleBoneParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "scale" )
        float3 _scale{};
    };

    namespace
    {
        /**
         * @brief 변환 복사, 위치 제약, 회전 제약입니다. 키는 `bone`, `target`, `maintain_offset`(처음 평가 때의 상대 위치를 유지),
         *        `CopyTransform` 에서만 `position` 과 `rotation`(기본은 둘 다 true)입니다.
         */
        class RigCopyTransformNode final : public RigNode
        {
        public:
            ENUM()
            enum class Mode : uint8
            {
                CopyTransform = 0,
                Position,
                Rotation,
            };

            /** @brief 종류는 만들 때 정한다(등록 줄의 `RigNodeEntry::create<RigCopyTransformNode, Mode::…>`). 위치 제약은 이동만, 회전 제약은 회전만 씁니다. */
            explicit RigCopyTransformNode( Mode mode )
                : RigNode{}
                , _mode{ mode }
                , _bPosition{ ( mode != Mode::Rotation ) ? SW_TRUE : SW_FALSE }
                , _bRotation{ ( mode != Mode::Position ) ? SW_TRUE : SW_FALSE }
            {
            }

            unique_ptr<RigNode> clone() const override
            {
                unique_ptr<RigCopyTransformNode> node = make_unique<RigCopyTransformNode>( *this );
                node->_bCaptured                      = SW_FALSE;
                return node;
            }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                // 위치 · 회전 고르기는 변환 복사만 받는다 — 위치 · 회전 제약은 공통 칸만 읽는다(그 키를 적으면 모르는 키다).
                if ( _mode != Mode::CopyTransform )
                    return readParams( element, issues, static_cast<RigConstraintParams&>( _params ) );
                if ( readParams( element, issues, _params ) == false )
                    return false;
                _bPosition = _params._bPosition ? SW_TRUE : SW_FALSE;
                _bRotation = _params._bRotation ? SW_TRUE : SW_FALSE;
                return true;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.tryGetBone( _params._bone, _bone ) && context.tryGetTarget( _params._target, _target ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                if ( _params._bMaintainOffset && _bCaptured == SW_FALSE )
                {
                    _offset    = target.makeRelative( pose.getModelTransform( _bone ) );
                    _bCaptured = SW_TRUE;
                }
                const RigidTransform desired =
                    _params._bMaintainOffset ? target.compose( _offset ) : target;
                if ( _bRotation == SW_TRUE )
                    pose.setModelRotation( _bone, desired._rotation );
                if ( _bPosition == SW_TRUE )
                    pose.setModelPosition( _bone, desired._position );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }
            void reset() override { _bCaptured = SW_FALSE; }

        private:
            RigCopyTransformParams _params{};
            RigidTransform         _offset{};
            uint32                 _bone{ 0 };
            uint32                 _target{ 0 };
            Mode                   _mode{ Mode::CopyTransform };
            uint8                  _bPosition{ SW_TRUE };
            uint8                  _bRotation{ SW_TRUE };
            uint8                  _bCaptured{ SW_FALSE };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, CopyTransform, "CopyTransform", &RigNodeEntry::create<RigCopyTransformNode, RigCopyTransformNode::Mode::CopyTransform>, R"(<item bone="{bone}" target="{target}" />)" );
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, Position, "Position", &RigNodeEntry::create<RigCopyTransformNode, RigCopyTransformNode::Mode::Position>, R"(<item bone="{bone}" target="{target}" />)" );
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, Rotation, "Rotation", &RigNodeEntry::create<RigCopyTransformNode, RigCopyTransformNode::Mode::Rotation>, R"(<item bone="{bone}" target="{target}" />)" );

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

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                _activeParent = _params._initial;
                return _params._initial < _params._listParent.size() || failParse( issues, "'initial' is out of range of 'parents'" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.tryGetBone( _params._bone, _bone ) == false )
                    return false;
                _listParent.clear();
                for ( const hashed_string& name : _params._listParent )
                {
                    uint32 target = 0;
                    if ( context.tryGetTarget( name, target ) == false )
                        return false;
                    _listParent.push_back( target );
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform parent{};
                if ( context._pInstance->tryResolveTarget( _listParent[_activeParent], pose, parent ) == false )
                    return;
                if ( _bCaptured == SW_FALSE || _bSwitchPending == SW_TRUE )
                {
                    // 처음이면 현재(애니메이션) 위치를, 바꿈이면 지난 출력 위치를 새 부모 기준으로 측정한다.
                    const RigidTransform from = _bCaptured == SW_TRUE ? _lastOutput : pose.getModelTransform( _bone );
                    _offset                   = parent.makeRelative( from );
                    _settleElapsed            = 0.0f;
                    _bCaptured                = SW_TRUE;
                    _bSwitchPending           = SW_FALSE;
                }
                RigidTransform relative = _offset;
                if ( _params._settleTime > Duration::zero() )
                {
                    const float32 settleSeconds = _params._settleTime.toSecondsFloat32(); // 누적기가 float 라 분모만 초로 바꾼다
                    _settleElapsed              = MathUtil::min( _settleElapsed + context._deltaSeconds, settleSeconds );
                    const float32 ratio         = _settleElapsed / settleSeconds;
                    const float32 eased         = MathUtil::smoothstep( 0.0f, 1.0f, ratio );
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

        protected:
            bool applyControl( const hashed_string& control, float32 value ) override
            {
                // 범위는 실수로 먼저 본다 — 2^32 이상을 uint32 로 바꾸면 UB 다.
                const bool                 bParentInRange = 0.0f <= value && value < static_cast<float32>( _listParent.size() );
                static const hashed_string kParent( "parent" );
                if ( control != kParent || bParentInRange == false )
                    return false;
                const uint32 parent = static_cast<uint32>( value );
                if ( parent != _activeParent )
                {
                    _activeParent   = parent;
                    _bSwitchPending = SW_TRUE;
                }
                return true;
            }

        private:
            RigParentSwitchParams _params{};
            vector<uint32>        _listParent{};
            RigidTransform        _offset{};
            RigidTransform        _lastOutput{};
            float32               _settleElapsed{ 0.0f };
            uint32                _bone{ 0 };
            uint32                _activeParent{ 0 };
            uint8                 _bCaptured{ SW_FALSE };
            uint8                 _bSwitchPending{ SW_FALSE };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, ParentSwitch, "ParentSwitch", &RigNodeEntry::create<RigParentSwitchNode>, R"(<item bone="{bone}"><parents><item>{target}</item></parents></item>)" );

        /** @brief 거리 제한입니다. 키는 `bone`, `target`, `min`, `max` 이며, 본을 대상에서 [min, max] 거리 안으로 옮깁니다. */
        class RigDistanceNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigDistanceNode>( *this ); }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                return _params._min <= _params._max || failParse( issues, "'min' must not be above 'max'" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.tryGetBone( _params._bone, _bone ) && context.tryGetTarget( _params._target, _target ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                const float3  targetPosition = target._position;
                const float3  offset         = pose.getModelPosition( _bone ) - targetPosition;
                const float32 distance       = offset.getLength();
                if ( distance < MathUtil::kEpsilon )
                    return;
                const float32 clamped = MathUtil::clamp( distance, _params._min, _params._max );
                if ( clamped != distance )
                    pose.setModelPosition( _bone, targetPosition + offset * ( clamped / distance ) );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigDistanceParams _params{};
            uint32            _bone{ 0 };
            uint32            _target{ 0 };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, Distance, "Distance", &RigNodeEntry::create<RigDistanceNode>, R"(<item bone="{bone}" target="{target}" max="1" />)" );

        /** @brief 회전 범위 제한입니다. 키는 `bone`, `min_degrees`, `max_degrees`([피치, 요, 롤], 레퍼런스 로컬 회전 기준)입니다. */
        class RigLimitRotationNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigLimitRotationNode>( *this ); }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                // 축마다 [min, max] 로 자른다 — 거꾸로 적은 축은 MathUtil::clamp 가 한쪽 끝으로 붙여 본이 그 각에 굳는다.
                const float3 low            = _params._min.radians();
                const float3 high           = _params._max.radians();
                const bool   bInvertedRange = high._x < low._x || high._y < low._y || high._z < low._z;
                return bInvertedRange == false || failParse( issues, "'min_degrees' must not be above 'max_degrees' on any axis" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.tryGetBone( _params._bone, _bone ) == false )
                    return false;
                _reference = context._pSkeleton->getBone( _bone )._referencePose._rotation;
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&   pose  = *context._pPose;
                const quaternion delta = ( _reference.inverse() * pose.getLocalRotation( _bone ) ).normalized();
                const float3     euler = delta.getEulerAngles();
                const float3     low   = _params._min.radians();
                const float3     high  = _params._max.radians();
                const float3     clamped{ MathUtil::clamp( euler._x, low._x, high._x ), MathUtil::clamp( euler._y, low._y, high._y ), MathUtil::clamp( euler._z, low._z, high._z ) };
                if ( clamped == euler )
                    return;
                pose.setLocalRotation( _bone, ( _reference * quaternion::makeFromYawPitchRoll( clamped ) ).normalized() );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigLimitRotationParams _params{};
            quaternion             _reference{};
            uint32                 _bone{ 0 };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, LimitRotation, "LimitRotation", &RigNodeEntry::create<RigLimitRotationNode>, R"(<item bone="{bone}" min_degrees="-45,-45,-45" max_degrees="45,45,45" />)" );

        /**
         * @brief 트위스트 분배(팔뚝 비틀림)입니다. 키는 `source`(손), `axis`(본 로컬 비틀림 축, 기본 +Y), `bones`(`[{ "bone", "weight" }]`)입니다.
         * @details 소스 본의 레퍼런스 기준 비틀림 각 θ 를 나눠 준다. 비틀림 본 b 는 로컬에 θ × weight 를 더 돌리고, 그 본이 소스의 조상이면
         *          소스에서 그만큼 뺀다(손이 두 번 돌지 않게 하려는 것이다). 손목을 돌릴 때 팔뚝이 사탕 포장지처럼 꼬이지 않는다.
         */
        class RigTwistDistributionNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigTwistDistributionNode>( *this ); }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                _axis = _params._axis.normalized();
                for ( const RigBoneWeightParams& entryParams : _params._listBone )
                {
                    TwistBone& entry = _listTwist.emplace_back();
                    entry._name      = entryParams._bone;
                    entry._weight    = entryParams._weight;
                }
                return _axis.getLengthSquared() >= 0.5f || failParse( issues, "'axis' must not be zero" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.tryGetBone( _params._source, _source ) == false )
                    return false;
                _sourceReference = context._pSkeleton->getBone( _source )._referencePose._rotation;
                _ancestorWeight  = 0.0f;
                for ( TwistBone& entry : _listTwist )
                {
                    if ( context.tryGetBone( entry._name, entry._bone ) == false )
                        return false;
                    entry._bAncestor = context._pSkeleton->hasAncestor( _source, entry._bone ) ? SW_TRUE : SW_FALSE;
                    if ( entry._bAncestor == SW_TRUE )
                        _ancestorWeight += entry._weight;
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&   pose  = *context._pPose;
                const quaternion delta = ( _sourceReference.inverse() * pose.getLocalRotation( _source ) ).normalized();
                quaternion       swing{};
                quaternion       twist{};
                delta.toSwingTwist( _axis, swing, twist );
                const float32 angle = twist.getTwistAngle( _axis );
                for ( const TwistBone& entry : _listTwist )
                {
                    const quaternion share = quaternion::makeFromAxisAngle( _axis, angle * entry._weight );
                    pose.setLocalRotation( entry._bone, ( pose.getLocalRotation( entry._bone ) * share ).normalized() );
                }
                // 조상이 더 돈 만큼 소스의 로컬 앞(부모 쪽)에서 되돌린다. 손의 모델 방향이 그대로 남는다.
                const quaternion ancestorShare = quaternion::makeFromAxisAngle( _axis, -angle * _ancestorWeight );
                pose.setLocalRotation( _source, ( ancestorShare * pose.getLocalRotation( _source ) ).normalized() );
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
            RigTwistDistributionParams _params{};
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
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, TwistDistribution, "TwistDistribution", &RigNodeEntry::create<RigTwistDistributionNode>, R"(<item source="{bone}"><bones><item bone="{bone1}" weight="0.5" /></bones></item>)" );

        /**
         * @brief 본 스케일입니다. 키는 `bone`, `scale`(로컬 스케일에 곱할 [x, y, z], 기본 0)입니다.
         * @details 스케일 0 은 그 본과 자손에 스킨된 정점을 본 원점으로 모아 숨긴다. 1인칭에서 머리만 숨기는 데 쓴다(언리얼 HideBoneByName 과 같은 방식).
         *          `weight_slot` 으로 켜고 끄면 가중치 섞기가 스케일을 1 에서 목표까지 보간한다.
         */
        class RigScaleBoneNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigScaleBoneNode>( *this ); }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                const bool bNegativeScale = _params._scale._x < 0.0f || _params._scale._y < 0.0f || _params._scale._z < 0.0f;
                return bNegativeScale == false || failParse( issues, "'scale' must not be negative" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.tryGetBone( _params._bone, _bone ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose  = *context._pPose;
                BoneTransform  local = pose.getLocal( _bone );
                local._scale         = float3::multiply( local._scale, _params._scale );
                pose.setLocal( _bone, local );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.push_back( _bone ); }

        private:
            RigScaleBoneParams _params{};
            uint32             _bone{ 0 };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, ScaleBone, "ScaleBone", &RigNodeEntry::create<RigScaleBoneNode>, R"(<item bone="{bone}" scale="1,1,1" />)" );
    } // namespace
} // namespace sw

#include "RigConstraintNodes.cpp.gen.inl"
