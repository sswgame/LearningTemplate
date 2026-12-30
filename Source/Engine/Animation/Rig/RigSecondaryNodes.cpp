#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 포즈의 모프 가중치(`<morphs><item morph weight/>`) 하나입니다. */
    REFLECT()
    struct RigDriverMorphParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "morph", Required )
        hashed_string _morph{};
        PROPERTY( Name = "weight", Required )
        float32 _weight{ 0.0f };
    };

    /** @brief 포즈의 보정 본(`<bones><item bone rotation translation/>`) 하나입니다. */
    REFLECT()
    struct RigCorrectiveBoneParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bone", Required )
        hashed_string _bone{};
        PROPERTY( Name = "rotation" )
        EulerAngles _rotation{};
        PROPERTY( Name = "translation", Units = m )
        float3 _translation{};
    };

    /** @brief 구동 포즈(`<poses><item …>`) 하나의 칸입니다. */
    REFLECT()
    struct RigDriverPoseParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "name", Required )
        hashed_string _name{};
        PROPERTY( Name = "rotation", Required )
        EulerAngles _rotation{};
        PROPERTY( Name = "morphs" )
        vector<RigDriverMorphParams> _listMorph{};
        PROPERTY( Name = "bones" )
        vector<RigCorrectiveBoneParams> _listBone{};
    };

    /** @brief 포즈 구동(`PoseDriver`)의 칸입니다. */
    REFLECT()
    struct RigPoseDriverParams : public RigNodeCommonParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "driver", Required )
        hashed_string _driver{};
        PROPERTY( Name = "radius_degrees", Min = 1.0, Max = 180.0 )
        Radians _radius{ Radians::fromDegrees( 45.0f ) };
        /** @brief 이보다 작은 포즈 가중치는 0 으로 둔다(언리얼 RBF WeightThreshold) — 가우스 핵은 먼 포즈도 0 이 아니라 모든 포즈의 보정을 늘 내던 것을 막는다. */
        PROPERTY( Name = "weight_threshold", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _weightThreshold{ 0.001f };
        PROPERTY( NonEmpty, Name = "poses" )
        vector<RigDriverPoseParams> _listPose{};
    };

    namespace
    {
        /**
         * @brief 스프링 체인(꼬리, 머리 가닥, 망토)입니다. 키는 `bones`, `stiffness`, `axis_pull`, `damping`, `gravity`, `particle_radius`, `fixedStep`,`max_substeps`,
         *        `joints`(`[{ "stiffness", "axis_pull", "damping", "gravity", "radius" }]` — 본 수 − 1 개, 입자마다 값),
         *        `teleport_distance`, `colliders`(`[{ "bone" 또는 "target", "shape", "a", "b", "radius" }]` — `target` 은 리그 목표라 다른 유닛의 본(망토가 몸의 엉덩이 · 다리)에 붙는다),
         *        `use_shared_colliders`(호스트가 준 충돌체, 즉 물리 에셋의 구와 캡슐도 사용)입니다. 멀리서 끄는 것은 공통 키 `max_lod`(LOD 등급, 꺼지고 켜질 때 페이드)입니다.
         */
        class RigSpringChainNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override
            {
                unique_ptr<RigSpringChainNode> node = make_unique<RigSpringChainNode>( *this );
                node->reset();
                return node;
            }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params, _settings ) == false )
                    return false;
                _settings._bUseGravityOverride = _params._gravity.has_value() ? SW_TRUE : SW_FALSE;
                _settings._gravityOverride     = _params._gravity.value_or( float3{} );
                for ( const RigSpringColliderParams& collider : _params._listCollider )
                {
                    if ( collider._boneName.empty() == collider._targetName.empty() )
                        return failParse( issues, "a spring collider needs exactly one of 'bone' or 'target'" );
                }
                // 입자마다의 물성(VRM 관절마다 값) — 적지 않은 키는 사슬 값이다. 길이는 본 수 − 1 이어야 한다(입자 하나에 하나).
                _settings._listParticle.clear();
                for ( const RigSpringJointParams& joint : _params._listJoint )
                {
                    // 덮어쓰기 사슬은 관절 중력이 사슬 중력을 갈아 끼우므로 적지 않은 관절은 사슬 값에서 시작한다. 덮어쓰지 않는 사슬은 더하는 값이라 0 이 사슬 값이다.
                    _settings._listParticle.push_back( RigSpringSettings::ParticleSettings{ joint._gravity.value_or( _settings._gravityOverride ), joint._stiffness.value_or( _settings._stiffness ),
                                                                                            joint._axisPull.value_or( _settings._axisPull ), joint._damping.value_or( _settings._damping ),
                                                                                            joint._radius.value_or( _settings._particleRadius ) } );
                }
                if ( _params._listBone.size() < 2 )
                    return failParse( issues, "'bones' needs at least two bones" );
                const bool bJointCountMismatch = _settings._listParticle.empty() == false && _settings._listParticle.size() + 1 != _params._listBone.size();
                return bJointCountMismatch == false || failParse( issues, "'joints' needs one entry per bone after the first" );
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.tryGetBones( _params._listBone, _listBone, true ) == false )
                    return false;
                _listCollider.clear();
                _listTargetCollider.clear();
                for ( const RigSpringColliderParams& namedCollider : _params._listCollider )
                {
                    if ( namedCollider._targetName.empty() == false )
                    {
                        TargetCollider targetCollider{ static_cast<const RigSpringCollider&>( namedCollider ), 0 }; // 이름 칸은 아래에서 번호로 푼다
                        if ( context.tryGetTarget( namedCollider._targetName, targetCollider._target ) == false )
                            return false;
                        _listTargetCollider.push_back( targetCollider );
                        continue;
                    }
                    RigSpringCollider collider = static_cast<const RigSpringCollider&>( namedCollider );
                    if ( context.tryGetBone( namedCollider._boneName, collider._bone ) == false )
                        return false;
                    _listCollider.push_back( collider );
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                const vector<RigSpringCollider>& listShared = context._pInstance->getSharedColliders();
                const bool                       bShared    = _params._bUseSharedColliders && listShared.empty() == false;
                if ( bShared == false && _listTargetCollider.empty() )
                {
                    _chain.simulate( _listBone, _settings, _listCollider, context );
                    recordMotion();
                    return;
                }
                _listScratchCollider.assign( _listCollider.begin(), _listCollider.end() );
                if ( bShared )
                    _listScratchCollider.insert( _listScratchCollider.end(), listShared.begin(), listShared.end() );
                // 목표에 붙은 충돌체는 이번 프레임 목표 자리로 모델 공간에 옮긴다. 목표가 아직 풀리지 않았으면(유닛이 붙기 전) 그 충돌체는 이번 프레임에 없다.
                for ( const TargetCollider& targetCollider : _listTargetCollider )
                {
                    RigidTransform target{};
                    if ( context._pInstance->tryResolveTarget( targetCollider._target, *context._pPose, target ) == false )
                        continue;
                    RigSpringCollider collider = targetCollider._collider;
                    collider._pointA           = target.transformPosition( collider._pointA );
                    collider._pointB           = target.transformPosition( collider._pointB );
                    collider._bone             = RigSpringCollider::kModelSpaceBone;
                    _listScratchCollider.push_back( collider );
                }
                _chain.simulate( _listBone, _settings, _listScratchCollider, context );
                recordMotion();
            }

            void prepare( const RigPrepareContext& /*context*/ ) override
            {
                // 출력 사본은 게임 스레드에서만 쓴다 — 지난 평가의 입자 속도 · 흔들림.
                _outputSpeed  = _speed;
                _outputOffset = _offset;
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.insert( inoutListBone.end(), _listBone.begin(), _listBone.end() ); }

            void reset() override
            {
                _chain.reset();
                _speed  = 0.0f;
                _offset = 0.0f;
            }

            void applyWorldOffset( const float3& delta ) override { _chain.applyWorldOffset( delta ); }

        protected:
            /**
             * @brief 출력: `speed`(지난 평가의 가장 빠른 입자 속도, m/s, 부품 교체 · 순간이동 뒤의 튐), `offset`(입자가 애니메이션 자세에서 가장 멀리 벗어난 거리, m. 사슬이 쉬는지).
             */
            span<const RigOutputPin> getOutputPins() const override
            {
                // 줄 차례가 `readOutput` 의 핀 번호다.
                static constexpr RigOutputPin kArrPin[] = {
                    { "speed" },
                    { "offset" },
                };
                return kArrPin;
            }
            bool readOutput( const RigOutputPinRef& ref, float32& outValue ) const override
            {
                outValue = ref._pin == 0 ? _outputSpeed : _outputOffset;
                return true;
            }

        private:
            /** @brief 시뮬레이션 뒤 입자 속도 · 흔들림을 적어 둡니다(워커 — 준비 단계가 출력 사본으로 옮긴다). */
            void recordMotion()
            {
                _speed  = _chain.computeMaxSpeed();
                _offset = _chain.computeMaxOffset();
            }

        private:
            RigSpringChainParams _params{}; ///< 물성 밖의 파일 칸(RigNodeParams.h). 물성은 `_settings`(RigSpringSettings 의 PROPERTY)다
            /** @brief 리그 목표에 붙은 충돌체입니다. 점은 목표 공간이다. */
            struct TargetCollider
            {
                RigSpringCollider _collider{};
                uint32            _target{ 0 };
            };

            vector<uint32>            _listBone{};
            vector<RigSpringCollider> _listCollider{};
            vector<TargetCollider>    _listTargetCollider{}; ///< 리그 목표(다른 유닛의 본)에 붙은 충돌체
            vector<RigSpringCollider> _listScratchCollider{};
            RigSpringChain            _chain{};
            RigSpringSettings         _settings{};
            float32                   _speed{ 0.0f };        ///< 지난 평가의 가장 빠른 입자 속도(m/s)
            float32                   _offset{ 0.0f };       ///< 지난 평가의 가장 큰 흔들림(m)
            float32                   _outputSpeed{ 0.0f };  ///< 게임 스레드 사본(준비 단계가 옮긴다)
            float32                   _outputOffset{ 0.0f }; ///< 게임 스레드 사본
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, SpringChain, "SpringChain", &RigNodeEntry::create<RigSpringChainNode>, R"(<item><bones><item>{bone1}</item><item>{bone}</item></bones></item>)" );

        /**
         * @brief 포즈 구동(RBF 포즈 드라이버)입니다. 키는 `driver`(관절), `radius_degrees`(가우스 폭), `poses`(`[{ "name", "rotation", "morphs": [{ "morph", "weight" }],
         *        "bones": [{ "bone", "rotation", "translation" }] }]`)입니다.
         * @details 관절의 레퍼런스 기준 회전과 포즈마다의 회전 사이 각으로 가우스 핵을 구하고, 바인딩할 때 푼 보간 행렬(Φ⁻¹)로 포즈 가중치를 낸다.
         *          포즈 위치에서는 그 포즈만 1 이다. `weight_threshold` 보다 작은 가중치는 0 으로 두고 그 포즈의 보정은 내지 않는다. 가중치만큼 보정 모프(`RigInstance::getMorphWeights`)와 보정 본(로컬 회전과 이동 덧셈)을 낸다.
         *          팔꿈치를 굽히면 팔뚝 근육을 보정하는 식이며, 언리얼의 Pose Driver 와 Maya 의 RBF 에 해당한다. 쉬는 포즈(출력 없음)도 데이터에 한 줄 넣는다.
         */
        class RigPoseDriverNode final : public RigNode
        {
        private:
            /** @brief 가우스 RBF 핵입니다. */
            static float32 computeKernel( float32 angle, float32 radius ) { return MathUtil::exp( -( angle * angle ) / ( radius * radius ) ); }

            /**
             * @brief n × n 행렬(행 우선)의 역행렬을 가우스-요르단 소거로 구합니다. 특이하면 false 를 반환합니다.
             * @details 포즈 구동의 포즈 수는 수 개에서 수십 개라서, 바인딩할 때 한 번만 푼다.
             */
            static bool invertMatrix( vector<float32> listMatrix, uint32 size, vector<float32>& outListInverse )
            {
                static constexpr float32 kSingularPivotSize = 1e-8f; ///< 축 원소가 이보다 작으면 특이 행렬이다(같은 회전의 포즈 둘)
                outListInverse.assign( MathUtil::multiplySize( size, size ), 0.0f );
                for ( uint32 index = 0; index < size; ++index )
                {
                    outListInverse[index * size + index] = 1.0f;
                }
                for ( uint32 column = 0; column < size; ++column )
                {
                    uint32  pivot     = column;
                    float32 pivotSize = MathUtil::abs( listMatrix[column * size + column] );
                    for ( uint32 row = column + 1; row < size; ++row )
                    {
                        if ( MathUtil::abs( listMatrix[row * size + column] ) > pivotSize )
                        {
                            pivot     = row;
                            pivotSize = MathUtil::abs( listMatrix[row * size + column] );
                        }
                    }
                    if ( pivotSize < kSingularPivotSize )
                        return false;
                    if ( pivot != column )
                    {
                        for ( uint32 item = 0; item < size; ++item )
                        {
                            std::swap( listMatrix[pivot * size + item], listMatrix[column * size + item] );
                            std::swap( outListInverse[pivot * size + item], outListInverse[column * size + item] );
                        }
                    }
                    const float32 scale = 1.0f / listMatrix[column * size + column];
                    for ( uint32 item = 0; item < size; ++item )
                    {
                        listMatrix[column * size + item] *= scale;
                        outListInverse[column * size + item] *= scale;
                    }
                    for ( uint32 row = 0; row < size; ++row )
                    {
                        if ( row == column )
                            continue;
                        const float32 factor = listMatrix[row * size + column];
                        if ( factor == 0.0f )
                            continue;
                        for ( uint32 item = 0; item < size; ++item )
                        {
                            listMatrix[row * size + item] -= factor * listMatrix[column * size + item];
                            outListInverse[row * size + item] -= factor * outListInverse[column * size + item];
                        }
                    }
                }
                return true;
            }

        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigPoseDriverNode>( *this ); }

            [[nodiscard]] bool parse( const XMLNode& element, ValidationContext& issues ) override
            {
                if ( readParams( element, issues, _params ) == false )
                    return false;
                _radius = _params._radius.radians();
                for ( const RigDriverPoseParams& poseParams : _params._listPose )
                {
                    DriverPose& pose = _listPose.emplace_back();
                    pose._name       = poseParams._name;
                    pose._rotation   = quaternion::makeFromYawPitchRoll( poseParams._rotation.radians() );
                    for ( const RigDriverMorphParams& morphParams : poseParams._listMorph )
                    {
                        RigNamedWeight morph{};
                        morph._name   = morphParams._morph;
                        morph._weight = morphParams._weight;
                        pose._listMorph.push_back( morph );
                    }
                    for ( const RigCorrectiveBoneParams& boneParams : poseParams._listBone )
                    {
                        CorrectiveBone& corrective = pose._listBone.emplace_back();
                        corrective._name           = boneParams._bone;
                        corrective._rotation       = quaternion::makeFromYawPitchRoll( boneParams._rotation.radians() );
                        corrective._translation    = boneParams._translation;
                    }
                }
                return true;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.tryGetBone( _params._driver, _driver ) == false )
                    return false;
                _driverReference = context._pSkeleton->getBone( _driver )._referencePose._rotation;
                for ( DriverPose& pose : _listPose )
                {
                    for ( CorrectiveBone& corrective : pose._listBone )
                    {
                        if ( context.tryGetBone( corrective._name, corrective._bone ) == false )
                            return false;
                    }
                }
                const uint32    poseCount = static_cast<uint32>( _listPose.size() );
                vector<float32> kernel( MathUtil::multiplySize( poseCount, poseCount ), 0.0f );
                for ( uint32 row = 0; row < poseCount; ++row )
                {
                    for ( uint32 column = 0; column < poseCount; ++column )
                    {
                        const float32 angle              = quaternion::getAngleBetween( _listPose[row]._rotation, _listPose[column]._rotation );
                        kernel[row * poseCount + column] = computeKernel( angle, _radius );
                    }
                }
                if ( invertMatrix( kernel, poseCount, _listInverseKernel ) == false )
                {
                    SW_LOG_ERROR_ID( "RigSecondaryNodes.RigPoseDriverTwo", "Rig '%#': pose driver '%#' has two poses at the same rotation", context._label, getName().c_str() );
                    return false;
                }
                _listPoseWeight.assign( poseCount, 0.0f );
                _listKernel.assign( poseCount, 0.0f );
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&   pose      = *context._pPose;
                const quaternion current   = ( _driverReference.inverse() * pose.getLocalRotation( _driver ) ).normalized();
                const uint32     poseCount = static_cast<uint32>( _listPose.size() );
                for ( uint32 index = 0; index < poseCount; ++index )
                {
                    _listKernel[index] = computeKernel( quaternion::getAngleBetween( current, _listPose[index]._rotation ), _radius );
                }
                for ( uint32 row = 0; row < poseCount; ++row )
                {
                    float32 weight = 0.0f;
                    for ( uint32 column = 0; column < poseCount; ++column )
                    {
                        weight += _listInverseKernel[row * poseCount + column] * _listKernel[column];
                    }
                    const float32 saturated = MathUtil::saturate( weight );
                    _listPoseWeight[row]    = saturated < _params._weightThreshold ? 0.0f : saturated;
                }
                for ( uint32 index = 0; index < poseCount; ++index )
                {
                    const float32     weight     = _listPoseWeight[index];
                    const DriverPose& driverPose = _listPose[index];
                    if ( weight <= 0.0f )
                        continue;
                    for ( const RigNamedWeight& morph : driverPose._listMorph )
                    {
                        context._pInstance->addMorphWeight( morph._name, morph._weight * weight * context._nodeWeight );
                    }
                    for ( const CorrectiveBone& corrective : driverPose._listBone )
                    {
                        BoneTransform local = pose.getLocal( corrective._bone );
                        local._rotation     = ( local._rotation * quaternion::slerp( quaternion::Identity, corrective._rotation, weight ) ).normalized();
                        local._translation  = local._translation + corrective._translation * weight;
                        pose.setLocal( corrective._bone, local );
                    }
                }
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                for ( const DriverPose& pose : _listPose )
                {
                    for ( const CorrectiveBone& corrective : pose._listBone )
                    {
                        VectorUtil::addUnique( inoutListBone, corrective._bone );
                    }
                }
            }

        private:
            RigPoseDriverParams _params{};
            struct CorrectiveBone
            {
                quaternion    _rotation{};
                float3        _translation{};
                hashed_string _name{};
                uint32        _bone{ 0 };
            };

            struct DriverPose
            {
                vector<RigNamedWeight> _listMorph{};
                vector<CorrectiveBone> _listBone{};
                quaternion             _rotation{};
                hashed_string          _name{};
            };

            vector<DriverPose> _listPose{};
            vector<float32>    _listInverseKernel{};
            vector<float32>    _listKernel{};
            vector<float32>    _listPoseWeight{};
            quaternion         _driverReference{};
            float32            _radius{ 0.785f };
            uint32             _driver{ 0 };
        };
        SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, PoseDriver, "PoseDriver", &RigNodeEntry::create<RigPoseDriverNode>, R"(<item driver="{bone}"><poses><item name="Pose" rotation="0,0,0" /></poses></item>)" );
    } // namespace
} // namespace sw

#include "RigSecondaryNodes.cpp.gen.inl"
