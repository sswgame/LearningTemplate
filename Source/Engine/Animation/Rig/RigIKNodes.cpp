#include "pch.h"

#include "Engine/Animation/Rig/RigIKNodes.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/RigidTransform.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [settings, bOk]           = reader.readProperties<RigSpringSettings>(); // 범위(비율 0..1, 스텝 > 0 등)는 PROPERTY 가 본다
                auto [params, bParamsRead]     = reader.readProperties<RigSpringChainParams>();
                _settings                      = settings;
                _params                        = params;
                bOk                            = reader.readNameList( _params, _params._listBone, Requirement::Required ) && bParamsRead && bOk;
                _settings._bUseGravityOverride = params._gravity.has_value() ? SW_TRUE : SW_FALSE;
                _settings._gravityOverride     = float3{};
                if ( params._gravity.has_value() )
                    _settings._gravityOverride = *params._gravity;
                const RigXMLList colliders = reader.readArray( _params, _params._listCollider, Requirement::Optional );
                for ( size_t index = 0; bOk && colliders.isValid() && index < colliders.size(); ++index )
                {
                    RigXMLReader colliderReader( colliders.at( index ), reader.getIssues() );
                    auto [colliderParams, bColliderRead] = colliderReader.readProperties<RigSpringColliderParams>();
                    auto [collider, bShapeRead]          = colliderReader.readProperties<RigSpringCollider>();
                    bOk                                  = colliderReader.finish() && bColliderRead && bShapeRead;
                    const NamedCollider namedCollider{ collider, colliderParams._bone, colliderParams._target };
                    if ( bOk && namedCollider._boneName.empty() == namedCollider._targetName.empty() )
                    {
                        reader.fail( "a spring collider needs exactly one of 'bone' or 'target'" );
                        return false;
                    }
                    _listNamedCollider.push_back( namedCollider );
                }
                // 입자마다의 물성(VRM 관절마다 값) — 적지 않은 키는 사슬 값이다. 길이는 본 수 − 1 이어야 한다(입자 하나에 하나).
                const RigXMLList joints = reader.readArray( _params, _params._listJoint, Requirement::Optional );
                _settings._listParticle.clear();
                for ( size_t index = 0; bOk && joints.isValid() && index < joints.size(); ++index )
                {
                    RigXMLReader jointReader( joints.at( index ), reader.getIssues() );
                    // 덮어쓰기 사슬은 관절 중력이 사슬 중력을 갈아 끼우므로 적지 않은 관절은 사슬 값에서 시작한다. 덮어쓰지 않는 사슬은 더하는 값이라 0 이 사슬 값이다.
                    RigSpringParticleSettings particle{ _settings._gravityOverride, _settings._stiffness, _settings._axisPull, _settings._damping, _settings._particleRadius };
                    bOk = jointReader.overlayProperties( particle );
                    bOk = jointReader.finish() && bOk;
                    _settings._listParticle.push_back( particle );
                }
                if ( bOk && _params._listBone.size() < 2 )
                {
                    reader.fail( "'bones' needs at least two bones" );
                    return false;
                }
                const bool bJointCountMismatch = _settings._listParticle.empty() == false && _settings._listParticle.size() + 1 != _params._listBone.size();
                if ( bOk && bJointCountMismatch )
                {
                    reader.fail( "'joints' needs one entry per bone after the first" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBones( _params._listBone, _listBone, true ) == false )
                    return false;
                _listCollider.clear();
                _listTargetCollider.clear();
                for ( const NamedCollider& namedCollider : _listNamedCollider )
                {
                    if ( namedCollider._targetName.empty() == false )
                    {
                        TargetCollider targetCollider{ namedCollider._collider, 0 };
                        if ( context.tryGetTarget( namedCollider._targetName, targetCollider._target ) == false )
                            return false;
                        _listTargetCollider.push_back( targetCollider );
                        continue;
                    }
                    RigSpringCollider collider = namedCollider._collider;
                    if ( context.findBone( namedCollider._boneName, collider._bone ) == false )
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
            struct NamedCollider
            {
                RigSpringCollider _collider{};
                hashed_string     _boneName{};
                hashed_string     _targetName{};
            };
            /** @brief 리그 목표에 붙은 충돌체입니다. 점은 목표 공간이다. */
            struct TargetCollider
            {
                RigSpringCollider _collider{};
                uint32            _target{ 0 };
            };

            vector<uint32>            _listBone{};
            vector<NamedCollider>     _listNamedCollider{};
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
                    if ( pivotSize < 1e-8f )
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

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]     = reader.readProperties<RigPoseDriverParams>(); // 1..180 도는 PROPERTY 가 본다
                _params                = params;
                _radius                = _params._radius.radians();
                const RigXMLList poses = reader.readArray( _params, _params._listPose, Requirement::Required );
                for ( size_t index = 0; bOk && poses.isValid() && index < poses.size(); ++index )
                {
                    RigXMLReader poseReader( poses.at( index ), reader.getIssues() );
                    auto [poseParams, bPoseRead] = poseReader.readProperties<RigDriverPoseParams>();
                    bOk                          = bPoseRead;
                    DriverPose pose{};
                    pose._name              = poseParams._name;
                    pose._rotation          = quaternion::makeFromYawPitchRoll( poseParams._rotation.radians() );
                    const RigXMLList morphs = poseReader.readArray( poseParams, poseParams._listMorph, Requirement::Optional );
                    for ( size_t morphIndex = 0; bOk && morphs.isValid() && morphIndex < morphs.size(); ++morphIndex )
                    {
                        RigXMLReader morphReader( morphs.at( morphIndex ), reader.getIssues() );
                        auto [morphProperties, bMorphRead] = morphReader.readProperties<RigDriverMorphParams>();
                        bOk                                = morphReader.finish() && bMorphRead;
                        RigNamedWeight morph{};
                        morph._name   = morphProperties._morph;
                        morph._weight = morphProperties._weight;
                        pose._listMorph.push_back( morph );
                    }
                    const RigXMLList bones = poseReader.readArray( poseParams, poseParams._listBone, Requirement::Optional );
                    for ( size_t boneIndex = 0; bOk && bones.isValid() && boneIndex < bones.size(); ++boneIndex )
                    {
                        RigXMLReader boneReader( bones.at( boneIndex ), reader.getIssues() );
                        auto [boneProperties, bBoneRead] = boneReader.readProperties<RigCorrectiveBoneParams>();
                        bOk                              = boneReader.finish() && bBoneRead;
                        CorrectiveBone corrective{};
                        corrective._name        = boneProperties._bone;
                        corrective._rotation    = quaternion::makeFromYawPitchRoll( boneProperties._rotation.radians() );
                        corrective._translation = boneProperties._translation;
                        pose._listBone.push_back( corrective );
                    }
                    bOk = poseReader.finish() && bOk;
                    _listPose.push_back( pose );
                }
                if ( bOk && _listPose.empty() )
                {
                    reader.fail( "'poses' must not be empty" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._driver, _driver ) == false )
                    return false;
                _driverReference = context._pSkeleton->getBone( _driver )._referencePose._rotation;
                for ( DriverPose& pose : _listPose )
                {
                    for ( CorrectiveBone& corrective : pose._listBone )
                    {
                        if ( context.findBone( corrective._name, corrective._bone ) == false )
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
            RigPoseDriverParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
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

        struct RigIKNodesInternal
        {
            /** @brief 보폭 워핑이 다리를 펴는 최대 비율(다리 길이 대비)입니다. 다 펴면 2 본 IK 의 무릎 방향이 정해지지 않는다. */
            static constexpr float32 kMaxLegExtension = 0.995f;

            /**
             * @brief 사슬의 관절 제한을 읽습니다. 형식은 `[{ "bone", "type": "Cone"|"Hinge", "swing_degrees", "twist_degrees", "axis", "min_degrees", "max_degrees" }]` 입니다.
             * @details 본 이름은 바인딩할 때 사슬 인덱스로 바꾼다(여기서는 이름과 값만 읽는다).
             */
            struct NamedJointLimit
            {
                hashed_string _bone{};
                RigJointLimit _limit{};
            };

            [[nodiscard]] static bool parseLimits( RigXMLReader& reader, const RigChainIKParams& chainParams, vector<NamedJointLimit>& outListNamedLimit )
            {
                const RigXMLList limits = reader.readArray( chainParams, chainParams._listLimit, Requirement::Optional );
                if ( reader.isOk() == false )
                    return false;
                for ( size_t index = 0; limits.isValid() && index < limits.size(); ++index )
                {
                    RigXMLReader limitReader( limits.at( index ), reader.getIssues() );
                    auto [params, bOk] = limitReader.readProperties<RigJointLimitParams>();
                    bOk                = limitReader.finish() && bOk;
                    if ( bOk == false || params._type == RigJointLimitKind::None )
                    {
                        reader.fail( "malformed limit (type is Cone or Hinge)" );
                        return false;
                    }
                    if ( params._maxAngle < params._minAngle )
                    {
                        reader.fail( "limit 'min_degrees' must not be above 'max_degrees'" );
                        return false;
                    }
                    NamedJointLimit namedLimit{};
                    namedLimit._bone              = params._bone;
                    namedLimit._limit._type       = params._type;
                    namedLimit._limit._swingLimit = params._swingLimit.radians();
                    namedLimit._limit._twistLimit = params._twistLimit.radians();
                    namedLimit._limit._minAngle   = params._minAngle.radians();
                    namedLimit._limit._maxAngle   = params._maxAngle.radians();
                    namedLimit._limit._hingeAxis  = params._axis.normalized();
                    if ( namedLimit._limit._hingeAxis.getLengthSquared() < 0.5f )
                        namedLimit._limit._hingeAxis = float3::UnitX;
                    outListNamedLimit.push_back( namedLimit );
                }
                return true;
            }

            /** @brief 두 마디 사슬의 본 셋(어깨 → 팔꿈치 → 손목, 엉덩 → 무릎 → 발목)입니다. 이름은 노드의 `parse` 가, 본 번호는 `bind` 가 채운다. */
            struct LimbBones
            {
                hashed_string      _rootName{};
                hashed_string      _midName{};
                hashed_string      _endName{};
                RigTwoBoneSettings _solve{}; ///< 2 본 IK 의 선택 값(굽는 쪽은 가운데 본 로컬). `bindSolve` 가 채우고, 부르지 않은 노드는 기본값이다
                uint32             _root{ 0 };
                uint32             _mid{ 0 };
                uint32             _end{ 0 };

                [[nodiscard]] bool bind( const RigBindContext& context )
                {
                    vector<uint32> listBone;
                    if ( context.findBones( { _rootName, _midName, _endName }, listBone, true ) == false )
                        return false;
                    _root = listBone[0];
                    _mid  = listBone[1];
                    _end  = listBone[2];
                    return true;
                }

                /**
                 * @brief 파일의 풀이 칸(`RigLimbSolveParams`)을 2 본 IK 설정으로 옮깁니다(`bind` 뒤에 부른다).
                 * @details 굽는 쪽은 파일에 레퍼런스 포즈의 모델 공간 방향으로 적는다(무릎은 앞, 팔꿈치는 뒤 — 본 로컬 축을 모르는 임포트 리그도 같은 데이터로 쓴다).
                 *          가운데 본 로컬로 바꿔 두면 풀 때마다 그 본의 지금 회전을 따라간다(허벅지가 틀어지면 무릎 방향도 함께 돈다).
                 */
                void bindSolve( const RigBindContext& context, const RigLimbSolveParams& params )
                {
                    _solve            = RigTwoBoneSettings{};
                    _solve._softRatio = params._softRatio;
                    if ( params._bendDirection.getLengthSquared() <= MathUtil::kEpsilon )
                        return;
                    const vector<float4x4>& listReference = context._pSkeleton->getReferenceModel();
                    _solve._bendDirection                 = float3::transform( params._bendDirection.normalized(), listReference[_mid].getRotationLossy().inverse() ).normalized();
                }

                /** @brief 본 셋을 @p inoutListBone 에 더합니다(`collectWrittenBones`). */
                void appendBones( vector<uint32>& inoutListBone ) const
                {
                    inoutListBone.push_back( _root );
                    inoutListBone.push_back( _mid );
                    inoutListBone.push_back( _end );
                }
            };

            /** @brief 다리 목록(`feet`)을 읽습니다 — 발 디딤 · 보폭 워핑이 함께 쓴다. 비면 실패입니다. */
            template <typename TParams, typename TFoot>
            [[nodiscard]] static bool parseLegs( RigXMLReader& reader, const TParams& params, vector<TFoot>& outListFoot )
            {
                const RigXMLList feet = reader.readArray( params, params._listFoot, Requirement::Required );
                bool             bOk  = reader.isOk();
                for ( size_t index = 0; bOk && feet.isValid() && index < feet.size(); ++index )
                {
                    RigXMLReader footReader( feet.at( index ), reader.getIssues() );
                    auto [leg, bLegRead] = footReader.readProperties<RigLegParams>();
                    bOk                  = footReader.finish() && bLegRead;
                    TFoot foot{};
                    foot._rootName = leg._root;
                    foot._midName  = leg._mid;
                    foot._endName  = leg._end;
                    outListFoot.push_back( foot );
                }
                if ( bOk && outListFoot.empty() )
                {
                    reader.fail( "'feet' must not be empty" );
                    return false;
                }
                return bOk;
            }

            /** @brief 제한 이름을 사슬 인덱스로 옮기고, 레퍼런스 회전과 본 축(본에서 다음 사슬 본으로 가는 방향, 본 자기 공간)을 채웁니다. */
            [[nodiscard]] static bool bindLimits( const RigBindContext& context, const vector<NamedJointLimit>& listNamedLimit, const vector<uint32>& listChainBone,
                                                  vector<RigJointLimit>& outListLimit )
            {
                outListLimit.assign( listChainBone.size(), RigJointLimit{} );
                if ( listNamedLimit.empty() )
                {
                    outListLimit.clear();
                    return true;
                }
                const vector<float4x4>& listReference = context._pSkeleton->getReferenceModel();
                for ( const NamedJointLimit& namedLimit : listNamedLimit )
                {
                    uint32 bone = 0;
                    if ( context.findBone( namedLimit._bone, bone ) == false )
                        return false;
                    const optional<size_t> chainFound = VectorUtil::findIndex( listChainBone, bone );
                    if ( chainFound.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "RigIKNodes.RigLimitBoneNot", "Rig '%#': limit bone '%#' is not in the chain", context._label, namedLimit._bone.c_str() );
                        return false;
                    }
                    const size_t   chainIndex = *chainFound;
                    RigJointLimit& limit      = outListLimit[chainIndex];
                    limit                     = namedLimit._limit;
                    limit._referenceRotation  = context._pSkeleton->getBone( bone )._referencePose._rotation;
                    if ( chainIndex + 1 < listChainBone.size() )
                    {
                        const float3 toNext   = listReference[listChainBone[chainIndex + 1]].getTranslation() - listReference[bone].getTranslation();
                        const float3 boneAxis = float3::transform( toNext, listReference[bone].getRotationLossy().inverse() ).normalized();
                        limit._boneAxis       = ( boneAxis.getLengthSquared() > 0.5f ) ? boneAxis : float3::UnitY;
                    }
                }
                return true;
            }

            static RigidTransform readBone( RigPoseBuffer& pose, uint32 bone ) { return RigidTransform{ pose.getModelPosition( bone ), pose.getModelRotation( bone ) }; }
        };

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

            /** @brief 종류는 만들 때 정한다(종류 표 `RigNodeType::create<RigCopyTransformNode, Mode::…>`). 위치 제약은 이동만, 회전 제약은 회전만 씁니다. */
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

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.findBone( _params._bone, _bone ) && context.tryGetTarget( _params._target, _target ); }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                if ( _params._bMaintainOffset && _bCaptured == SW_FALSE )
                {
                    _offset    = target.makeRelative( RigIKNodesInternal::readBone( pose, _bone ) );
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
            RigCopyTransformParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            RigidTransform         _offset{};
            uint32                 _bone{ 0 };
            uint32                 _target{ 0 };
            Mode                   _mode{ Mode::CopyTransform };
            uint8                  _bPosition{ SW_TRUE };
            uint8                  _bRotation{ SW_TRUE };
            uint8                  _bCaptured{ SW_FALSE };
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
                const bool bOk       = bRead && reader.readNameList( _params, _params._listParent, Requirement::Required );
                if ( bOk && _params._initial >= _params._listParent.size() )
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
                    const RigidTransform from = _bCaptured == SW_TRUE ? _lastOutput : RigIKNodesInternal::readBone( pose, _bone );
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
            RigParentSwitchParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            vector<uint32>        _listParent{};
            RigidTransform        _offset{};
            RigidTransform        _lastOutput{};
            float32               _settleElapsed{ 0.0f };
            uint32                _bone{ 0 };
            uint32                _activeParent{ 0 };
            uint8                 _bCaptured{ SW_FALSE };
            uint8                 _bSwitchPending{ SW_FALSE };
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

            [[nodiscard]] bool bind( const RigBindContext& context ) override { return context.findBone( _params._bone, _bone ) && context.tryGetTarget( _params._target, _target ); }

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
                _axis                  = _params._axis.normalized();
                const RigXMLList bones = reader.readArray( _params, _params._listBone, Requirement::Required );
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
        /**
         * @brief 2 본 IK(팔, 다리, 손 IK)입니다. 키는 `root`, `mid`, `end`, `target`, `pole`(대상, 선택), `match_rotation`(끝 본 회전을 대상 회전으로 맞춤),
         *        `keep_end_rotation`(기본 true, 끝 본의 모델 회전을 애니메이션 값으로 유지), `bend_direction` · `soft_ratio`(`RigLimbSolveParams`)입니다.
         * @details 왼손을 무기 손잡이 소켓에 붙이려면 `target` 을 무기 유닛의 `Grip` 소켓(space = 오른손)으로 두고 `match_rotation` 을 켠다. 그러면 손이 손잡이 방향으로 돈다.
         *          손을 벽 · 난간에 짚게 하려면 `target` 을 접촉 대상(`trace_from` — `RigTargetKind::Trace`)으로 둔다. 대상 가중치(닿고 놓을 때 `blend_speed` 로 오르내린다)만큼
         *          목표가 애니메이션 손 자리에서 접촉점으로 옮겨 가므로 손이 튀지 않는다.
         */
        class RigTwoBoneIKNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigTwoBoneIKNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]     = reader.readProperties<RigTwoBoneIKParams>();
                auto [solve, bSolveOk] = reader.readProperties<RigLimbSolveParams>();
                _params                = params;
                _solveParams           = solve;
                _limb._rootName        = _params._root;
                _limb._midName         = _params._mid;
                _limb._endName         = _params._end;
                return bOk && bSolveOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( _limb.bind( context ) == false || context.tryGetTarget( _params._target, _target ) == false )
                    return false;
                _limb.bindSolve( context, _solveParams );
                _pole = MathUtil::kMaxUInt32;
                if ( _params._pole.empty() == false && context.tryGetTarget( _params._pole, _pole ) == false )
                    return false;
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                const float32 targetWeight = context._pInstance->getTargetWeight( _target );
                if ( targetWeight < 1.0f )
                {
                    const quaternion endAnimated = pose.getModelRotation( _limb._end );
                    target._position             = float3::lerp( pose.getModelPosition( _limb._end ), target._position, targetWeight );
                    target._rotation             = quaternion::slerp( endAnimated, target._rotation, targetWeight );
                }
                RigidTransform   pole{};
                const bool       bPole     = _pole != MathUtil::kMaxUInt32 && context._pInstance->tryResolveTarget( _pole, pose, pole );
                const quaternion endBefore = pose.getModelRotation( _limb._end );
                (void)RigIKSolver::solveTwoBone( pose, _limb._root, _limb._mid, _limb._end, target._position, bPole ? &pole._position : nullptr, _limb._solve, *context._pSpace );
                _reachError = ( pose.getModelPosition( _limb._end ) - target._position ).getLength();
                if ( _params._bMatchRotation )
                    pose.setModelRotation( _limb._end, target._rotation );
                else if ( _params._bKeepEndRotation )
                    pose.setModelRotation( _limb._end, endBefore );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { _limb.appendBones( inoutListBone ); }

            void prepare( const RigPrepareContext& /*context*/ ) override
            {
                _outputReachError = _reachError; // 게임 스레드 사본 — 지난 평가의 값(`getOutputValue`)
            }

        protected:
            /**
             * @brief 출력: `reach_error`(지난 평가에서 풀이 뒤 끝 본과 목표 사이 거리, 미터 · 팔이 닿지 않으면 0 보다 크다).
             * @details 손이 총 손잡이 · 받침에 닿는지를 사진 대신 값으로 본다(시나리오 감시). 언리얼 Two Bone IK 의 닿음 디버그 자리다.
             */
            span<const RigOutputPin> getOutputPins() const override
            {
                static constexpr RigOutputPin kArrPin[] = {
                    { "reach_error" },
                };
                return kArrPin;
            }
            bool readOutput( const RigOutputPinRef& /*ref*/, float32& outValue ) const override
            {
                // 핀이 하나다
                outValue = _outputReachError;
                return true;
            }

        private:
            RigTwoBoneIKParams            _params{};      ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            RigLimbSolveParams            _solveParams{}; ///< 같은 요소의 풀이 칸(묶을 때 `_limb._solve` 로 옮긴다)
            RigIKNodesInternal::LimbBones _limb{};
            uint32                        _target{ 0 };
            uint32                        _pole{ MathUtil::kMaxUInt32 };
            float32                       _reachError{ 0.0f };       ///< 지난 평가의 끝 본 ↔ 목표 거리(워커가 쓴다)
            float32                       _outputReachError{ 0.0f }; ///< 게임 스레드 사본(`prepare` 가 옮긴다)
        };

        /**
         * @brief 사슬 IK(FABRIK 또는 CCD)입니다. 키는 `bones`(루트에서 끝으로), `target`, `iterations`, `tolerance`, `max_step_degrees`(CCD), `limits`, `match_rotation` 입니다.
         */
        class RigChainIKNode final : public RigNode
        {
        public:
            /** @brief FABRIK 인지 CCD 인지는 만들 때 정한다(종류 표 `RigNodeType::create<RigChainIKNode, true>` 가 FABRIK). */
            explicit RigChainIKNode( bool bFABRIK )
                : RigNode{}
                , _bFABRIK{ bFABRIK ? SW_TRUE : SW_FALSE }
            {
            }

            unique_ptr<RigNode> clone() const override { return make_unique<RigChainIKNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                // 한 관절의 회전 상한은 CCD 만 받는다 — FABRIK 은 사슬 공통 칸만 읽는다(그 키를 적으면 모르는 키다).
                bool bOk = false;
                if ( _bFABRIK == SW_TRUE )
                {
                    auto [params, bRead]                      = reader.readProperties<RigChainIKParams>();
                    static_cast<RigChainIKParams&>( _params ) = params;
                    bOk                                       = bRead;
                }
                else
                {
                    auto [params, bRead] = reader.readProperties<RigCCDChainParams>();
                    _params              = params;
                    bOk                  = bRead;
                }
                _settings._iterationCount = _params._iterations;
                _settings._tolerance      = _params._tolerance;
                _settings._maxStepAngle   = _params._maxStep.radians();
                bOk                       = reader.readNameList( _params, _params._listBone, Requirement::Required ) && bOk;
                bOk                       = bOk && RigIKNodesInternal::parseLimits( reader, _params, _listNamedLimit );
                if ( bOk && _params._listBone.size() < 2 )
                {
                    reader.fail( "'bones' needs at least two bones" );
                    return false;
                }
                const bool bFABRIKTooLong = _bFABRIK == SW_TRUE && _params._listBone.size() > RigIKSolver::kMaxChainBone;
                if ( bOk && bFABRIKTooLong )
                {
                    reader.fail( "'bones' has more bones than a FABRIK chain holds (RigIKSolver::kMaxChainBone)" );
                    return false;
                }
                return bOk;
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                return context.findBones( _params._listBone, _listBone, true ) && context.tryGetTarget( _params._target, _target ) &&
                       RigIKNodesInternal::bindLimits( context, _listNamedLimit, _listBone, _listLimit );
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                RigidTransform target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                if ( _bFABRIK == SW_TRUE )
                    (void)RigIKSolver::solveFABRIK( pose, _listBone, target._position, _listLimit, _settings, *context._pSpace );
                else
                    (void)RigIKSolver::solveCCD( pose, _listBone, target._position, _listLimit, _settings, *context._pSpace );
                if ( _params._bMatchRotation )
                    pose.setModelRotation( _listBone.back(), target._rotation );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override { inoutListBone.insert( inoutListBone.end(), _listBone.begin(), _listBone.end() ); }

        private:
            RigCCDChainParams                           _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            vector<RigIKNodesInternal::NamedJointLimit> _listNamedLimit{};
            vector<uint32>                              _listBone{};
            vector<RigJointLimit>                       _listLimit{};
            RigChainSettings                            _settings{};
            uint32                                      _target{ 0 };
            uint8                                       _bFABRIK{ SW_TRUE };
        };

        /**
         * @brief 조준과 시선(Aim, LookAt)입니다. 키는 `bone`, `target`, `aim_axis`(본 로컬, 기본 +Z), `max_degrees`(애니메이션 방향에서 벗어날 수 있는 상한),
         *        `chain`(`[{ "bone", "weight", "max_degrees" }]`, 조준 본의 조상들이 루트 쪽부터 회전을 나눠 받음 — 본마다 상한이 따로다),
         *        `offset`(겨누는 선이 나가는 점 — 눈 · 총구), `up_axis`(조준 뒤 모델의 위를 향하게 둘 축)입니다.
         * @details 등뼈 → 목 → 머리 순으로 남은 회전의 몫을 받고, 본 하나가 상한에 막히면 남은 몫은 다음 본이 받는다(마지막 조준 본이 나머지를 맡는다).
         *          언리얼 Look At · Control Rig Aim 체인과 같은 분배다. `offset` · `up_axis` 는 ozz `IKAimJob` 의 offset · up 과 같은 풀이다(`RigIKSolver::computeOffsetAimAxis` · `alignUpAxis`).
         */
        class RigAimNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigAimNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]     = reader.readProperties<RigAimParams>(); // 0..180 도는 PROPERTY 가 본다
                _params                = params;
                _maxAngle              = _params._maxAngle.radians();
                _aimAxis               = _params._aimAxis.normalized();
                const RigXMLList chain = reader.readArray( _params, _params._listChain, Requirement::Optional );
                for ( size_t index = 0; bOk && chain.isValid() && index < chain.size(); ++index )
                {
                    RigXMLReader entryReader( chain.at( index ), reader.getIssues() );
                    auto [entryParams, bEntryRead] = entryReader.readProperties<RigAimChainParams>();
                    bOk                            = entryReader.finish() && bEntryRead;
                    ChainEntry entry{};
                    entry._name     = entryParams._bone;
                    entry._weight   = entryParams._weight;
                    entry._maxAngle = entryParams._maxAngle.radians();
                    _listChain.push_back( entry );
                }
                if ( bOk && _aimAxis.getLengthSquared() < 0.5f )
                {
                    reader.fail( "'aim_axis' must not be zero" );
                    return false;
                }
                // 나란한 위 축은 조준 방향 둘레로 돌려도 움직이지 않아 정렬이 말없이 꺼진다.
                const float3 upAxis      = _params._upAxis.normalized();
                const bool   bUpAlongAim = upAxis.getLengthSquared() > 0.0f && upAxis.cross( _aimAxis ).getLengthSquared() < MathUtil::kEpsilon;
                if ( bOk && bUpAlongAim )
                {
                    reader.fail( "'up_axis' must not be parallel to 'aim_axis'" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._bone, _bone ) == false || context.tryGetTarget( _params._target, _target ) == false )
                    return false;
                _offset = _params._offset;
                _upAxis = _params._upAxis.normalized(); // 0 벡터는 0 으로 남는다(위 축 없음)
                if ( _params._bAimAxisInModel )
                {
                    // 모델 공간 축 · 오프셋을 레퍼런스 포즈의 본 로컬 값으로 바꾼다. 원형(`_params`)의 값은 그대로 두어 다시 묶어도 같은 값이다.
                    const vector<float4x4>& listReference = context._pSkeleton->getReferenceModel();
                    const quaternion        boneFromModel = listReference[_bone].getRotationLossy().inverse();
                    _aimAxis                              = float3::transform( _params._aimAxis.normalized(), boneFromModel ).normalized();
                    _offset                               = float3::transform( _offset, boneFromModel );
                    _upAxis                               = float3::transform( _upAxis, boneFromModel );
                }
                for ( ChainEntry& entry : _listChain )
                {
                    if ( context.findBone( entry._name, entry._bone ) == false )
                        return false;
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer&       pose  = *context._pPose;
                const RigSolveSpace& space = *context._pSpace;
                RigidTransform       target{};
                if ( context._pInstance->tryResolveTarget( _target, pose, target ) == false )
                    return;
                // 상한은 애니메이션 방향 기준이다. 목표 방향을 그 원뿔 안으로 먼저 잘라 둔다.
                const float3 bonePosition = pose.getModelPosition( _bone );
                const float3 toTarget     = space.projectVector( target._position - bonePosition );
                // 오프셋(눈 · 총구)이 있으면 본 원점에서 겨눌 방향이 목표 거리에 따라 달라진다 — 그 방향을 조준 축으로 쓴다. 오프셋이 없으면 `_aimAxis` 그대로다.
                float3 offset = float3::multiply( _offset, pose.getModelScale( _bone ) );
                if ( space._bPlanar == SW_TRUE )
                {
                    // 평면 밖 성분은 목표 거리(평면에 내린 값)와 견줄 수 없다. 사슬도 평면 법선 둘레로만 돌아 아래에서 다시 구할 때도 이 값이 맞다.
                    const quaternion boneRotation = pose.getModelRotation( _bone );
                    offset                        = float3::transform( space.projectVector( float3::transform( offset, boneRotation ) ), boneRotation.inverse() );
                }
                const float3 aimAxis  = RigIKSolver::computeOffsetAimAxis( _aimAxis, offset, toTarget.getLength() );
                const float3 animated = space.projectVector( float3::transform( aimAxis, pose.getModelRotation( _bone ) ) ).normalized();
                if ( animated.getLengthSquared() < 0.5f || toTarget.getLengthSquared() < 1e-8f )
                    return;
                const float32    distance = toTarget.getLength();
                const quaternion turn     = quaternion::rotateTowards( quaternion::Identity, quaternion::fromToRotation( animated, toTarget ), _maxAngle );
                const float3     aimPoint = bonePosition + float3::transform( animated, turn ) * distance;

                for ( const ChainEntry& entry : _listChain )
                {
                    const float3 currentAim = space.projectVector( float3::transform( aimAxis, pose.getModelRotation( _bone ) ) );
                    const float3 desired    = space.projectVector( aimPoint - pose.getModelPosition( _bone ) );
                    if ( currentAim.getLengthSquared() < 1e-8f || desired.getLengthSquared() < 1e-8f )
                        continue;
                    const quaternion delta = quaternion::fromToRotation( currentAim, desired );
                    pose.rotateModel( entry._bone,
                                      quaternion::rotateTowards( quaternion::Identity, quaternion::slerp( quaternion::Identity, delta, entry._weight ), entry._maxAngle ) );
                }
                // 사슬이 조준 본을 옮겼으면 목표까지의 거리가 달라졌다 — 오프셋 조준 축을 지금 거리로 다시 구한다.
                const float3 finalAxis = RigIKSolver::computeOffsetAimAxis( _aimAxis, offset, ( aimPoint - pose.getModelPosition( _bone ) ).getLength() );
                (void)RigIKSolver::aimBone( pose, _bone, finalAxis, aimPoint, MathUtil::kPi, 1.0f, space );
                const bool bAlignUp = _upAxis.getLengthSquared() > MathUtil::kEpsilon && space._bPlanar == SW_FALSE;
                if ( bAlignUp )
                    (void)RigIKSolver::alignUpAxis( pose, _bone, finalAxis, _upAxis, float3::UnitY );
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                for ( const ChainEntry& entry : _listChain )
                {
                    inoutListBone.push_back( entry._bone );
                }
                inoutListBone.push_back( _bone );
            }

        private:
            RigAimParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            struct ChainEntry
            {
                hashed_string _name{};
                float32       _weight{ 0.0f };
                float32       _maxAngle{ MathUtil::kPi }; ///< 이 본이 애니메이션 방향에서 돌 수 있는 상한(라디안)
                uint32        _bone{ 0 };
            };

            vector<ChainEntry> _listChain{};
            float3             _aimAxis{ 0.0f, 0.0f, 1.0f };
            float3             _offset{}; ///< 겨누는 선이 나가는 점(본 로컬). `bind` 가 채운다
            float3             _upAxis{}; ///< 모델의 위를 향하게 둘 본 로컬 축(0 이면 없음). `bind` 가 채운다
            float32            _maxAngle{ MathUtil::kPi };
            uint32             _bone{ 0 };
            uint32             _target{ 0 };
        };

        /**
         * @brief 발 디딤(Foot Placement)입니다. 키는 `pelvis`, `feet`(`[{ "root", "mid", "end" }]`), `trace_up`, `trace_down`, `max_pelvis_drop`, `max_raise`,
         *        `interp_speed`(초당 따라잡는 비율), `align_to_normal`, `max_align_degrees`, `high_step_gain`, `bend_direction` · `soft_ratio`(`RigLimbSolveParams`)입니다.
         *        몸 입력의 눌린 깊이만큼 발 기준면이 낮아집니다.
         * @details 게임 스레드 준비 단계에서 발마다(지난 평가의 애니메이션 발 위치) 위에서 아래로 땅 광선을 쏜다. 평가에서는 발마다 땅 높이(유닛 바닥 기준)를
         *          부드럽게 따라가고, 낮은 쪽만큼 골반을 내린 뒤, 2 본 IK 로 발을 땅에 올리고 법선에 맞춰 돌린다. 언리얼의 Foot Placement 와 Leg IK 에 해당한다.
         *          체형(본 비율)이 다리 길이를 바꾸면 애니메이션의 디딘 발이 그만큼 땅 아래 · 위에 온다 — 다리 길이 비(지금 포즈의 마디 길이 ÷ 레퍼런스)만큼
         *          골반 → 발목 세로 거리를 늘이고 줄인다(언리얼 IK Retargeter 의 골반 높이 비, 유니티 휴머노이드의 다리 길이 정규화). 비율이 없으면 포즈를 바꾸지 않는다.
         */
        class RigFootPlacementNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigFootPlacementNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]     = reader.readProperties<RigFootPlacementParams>();
                auto [solve, bSolveOk] = reader.readProperties<RigLimbSolveParams>();
                _params                = params;
                _solveParams           = solve;
                _maxAlignAngle         = _params._maxAlignAngle.radians();
                bOk                    = RigIKNodesInternal::parseLegs( reader, _params, _listFoot ) && bOk && bSolveOk;
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._pelvis, _pelvis ) == false )
                    return false;
                const vector<float4x4>& listReference = context._pSkeleton->getReferenceModel();
                for ( Foot& foot : _listFoot )
                {
                    if ( foot.bind( context ) == false )
                        return false;
                    foot.bindSolve( context, _solveParams );
                    foot._animatedModel = listReference[foot._end].getTranslation();
                    // 디딘 발의 발목 높이 — 발바닥 틈(`sole_gap`)의 기준이다. 엉덩 관절 높이는 쉬는 자세의 다리 길이 보정(`rest_leg_lift`)의 기준이다.
                    foot._referenceAnkleY = foot._animatedModel._y;
                    foot._referenceHipY   = listReference[foot._root].getTranslation()._y;
                }
                return true;
            }

            void prepare( const RigPrepareContext& context ) override
            {
                float3        up      = float3::transformVector( float3::UnitY, context._worldFromModel );
                const float32 upScale = up.getLength();
                _modelPerWorld        = upScale > MathUtil::kEpsilon ? 1.0f / upScale : 1.0f; // 눌린 깊이(월드 m)를 모델 공간으로
                up                    = up.normalized();
                float4x4 modelFromWorld{};
                bool     bInverted = false; // 땅 질의가 없거나 닿는 발이 없는 프레임은 4x4 역행렬을 풀지 않는다
                // 출력 사본은 게임 스레드에서만 쓴다 — 지난 평가의 골반 · 발 높이(`getOutputValue`).
                getOutputValue( OutputPin::PelvisOffset ) = _pelvisOffset;
                getOutputValue( OutputPin::FootLift )     = _footLift;
                getOutputValue( OutputPin::LegLift )      = _legLift;
                getOutputValue( OutputPin::RestLegLift )  = _restLegLift;
                getOutputValue( OutputPin::SoleGap )      = _soleGap;
                getOutputValue( OutputPin::SoleGapPeak )  = MathUtil::max( _soleGapPeak, _soleGapPeakPrevious );
                uint32 hitCount                           = 0;
                for ( const Foot& foot : _listFoot )
                {
                    hitCount += foot._bHit == SW_TRUE ? 1u : 0u;
                }
                getOutputValue( OutputPin::GroundHits ) = static_cast<float32>( hitCount );
                for ( Foot& foot : _listFoot )
                {
                    foot._outputOffset = foot._offset;
                    foot._bHit         = SW_FALSE;
                    if ( context._pGroundQuery == nullptr )
                        continue;
                    // 발 위치(바닥 높이로 내린 값) 위 trace_up 에서 아래로 trace_up + trace_down 만큼 쏜다.
                    const float3 footOnFloor{ foot._animatedModel._x, 0.0f, foot._animatedModel._z };
                    const float3 origin = float3::transform( footOnFloor, context._worldFromModel ) + up * _params._traceUp;
                    RigGroundHit hit{};
                    if ( context._pGroundQuery->raycastGround( origin, -up, _params._traceUp + _params._traceDown, hit ) == false )
                        continue;
                    if ( hit._normal.getLengthSquared() <= MathUtil::kEpsilon )
                    {
                        SW_LOG_ERROR_ONCE_ID( "Rig.GroundNormalMissing", "Rig ground query hit at (%#, %#, %#) without a normal - the foot does not plant there", hit._position._x, hit._position._y,
                                              hit._position._z );
                        continue;
                    }
                    if ( bInverted == false )
                    {
                        modelFromWorld = context._worldFromModel.inverseAffine();
                        bInverted      = true;
                    }
                    foot._hitModel    = float3::transform( hit._position, modelFromWorld );
                    foot._normalModel = float3::transformVector( hit._normal, modelFromWorld ).normalized();
                    foot._bHit        = SW_TRUE;
                }
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose   = *context._pPose;
                const float32  blend  = ( _params._interpSpeed > 0.0f ) ? MathUtil::saturate( _params._interpSpeed * context._deltaSeconds ) : 1.0f;
                float32        lowest = 0.0f;
                // 체형이 바꾼 다리 길이 — 엉덩 관절 → 디딘 발목의 세로 거리를 다리 길이 비만큼 늘인다(두 마디가 같은 비율이면 정확하다).
                float32 legLiftSum  = 0.0f;
                float32 restLiftSum = 0.0f;
                for ( Foot& foot : _listFoot )
                {
                    const float3  rootModel = pose.getModelPosition( foot._root );
                    const float3  midModel  = pose.getModelPosition( foot._mid );
                    const float3  endModel  = pose.getModelPosition( foot._end );
                    const float32 length    = ( midModel - rootModel ).getLength() + ( endModel - midModel ).getLength();
                    // 체형이 준 비만 본다 — 분모는 지금 클립의 로컬 뼈 길이(부모 스케일 전)다. 바인드 포즈 길이로 나누면 클립이 실은 뼈 길이 차이까지
                    // 체형으로 오인해 기본 몸에서도 골반을 옮겼다(UBC 플레이어 5 cm — 1인칭 손이 시점 총에 닿지 못했다).
                    const float32 restLength = pose.getLocalTranslation( foot._mid ).getLength() + pose.getLocalTranslation( foot._end ).getLength();
                    // 비는 체형이 정한 값이라 자세가 바뀌어도 같아야 한다. 뼈 길이의 실수 잡음(1e-7)이 섞이면 1인칭 눈높이(`rest_leg_lift`)가 틱마다 흔들려
                    // 되살린 리플레이가 기록과 갈렸다. 체형 비의 눈금(1e-4)으로 맞춘다.
                    // shortcut: 눈금 경계에 걸린 비는 자세에 따라 한 눈금 오갈 수 있다 — 체형 데이터가 비를 직접 싣게 되면 그 값을 쓴다.
                    constexpr float32 kRatioStep = 1.0e-4f;
                    const float32     rawRatio   = restLength > MathUtil::kEpsilon ? length / restLength : 1.0f;
                    const float32     ratio      = MathUtil::round( rawRatio / kRatioStep ) * kRatioStep;
                    foot._legLift                = ( ratio - 1.0f ) * ( rootModel._y - foot._referenceAnkleY );
                    legLiftSum += foot._legLift;
                    restLiftSum += ( ratio - 1.0f ) * ( foot._referenceHipY - foot._referenceAnkleY );
                }
                _legLift     = _listFoot.empty() ? 0.0f : legLiftSum / static_cast<float32>( _listFoot.size() );
                _restLegLift = _listFoot.empty() ? 0.0f : restLiftSum / static_cast<float32>( _listFoot.size() );
                // 눌린 눈 · 모래는 땅 광선이 맞히는 바닥보다 낮게 그려진다 — 발 기준면을 그만큼 낮춘다(광선이 없어도).
                const float32 sink = context._pInstance->getBodyInput().getGroundSink() * _modelPerWorld;
                for ( Foot& foot : _listFoot )
                {
                    foot._animatedModel  = pose.getModelPosition( foot._end ) + float3{ 0.0f, foot._legLift, 0.0f };
                    const float32 ground = ( foot._bHit == SW_TRUE ? foot._hitModel._y : 0.0f ) - sink;
                    const float32 goal   = MathUtil::clamp( ground, -_params._maxPelvisDrop, _params._maxRaise );
                    foot._offset         = foot._bInitialized == SW_TRUE ? MathUtil::lerp( foot._offset, goal, blend ) : goal;
                    foot._bInitialized   = SW_TRUE;
                    lowest               = MathUtil::min( lowest, foot._offset );
                }
                // 골반은 가장 낮은 발만큼 내린다. 높은 쪽 발은 무릎을 굽혀 올린다.
                const float32 pelvisGoal = MathUtil::max( lowest, -_params._maxPelvisDrop );
                _pelvisOffset            = _bPelvisInitialized == SW_TRUE ? MathUtil::lerp( _pelvisOffset, pelvisGoal, blend ) : pelvisGoal;
                _bPelvisInitialized      = SW_TRUE;
                // 굽 높이(발 들림)는 골반과 발 목표를 함께 올린다 — 다리 길이는 그대로라 IK 가 같은 자세를 풀고 발바닥이 땅 + 굽에 선다(언리얼 Leg IK 의 발 높이 보정).
                // 굽은 장비가 바꿀 때만 바뀌므로 부드럽게 따라가지 않고 바로 건다.
                const float32 lift = context._pInstance->getBodyInput().getFootLift();
                _footLift          = lift;
                pose.setModelPosition( _pelvis, pose.getModelPosition( _pelvis ) + float3{ 0.0f, _pelvisOffset + lift + _legLift, 0.0f } );

                const float32 stepGain = context._pInstance->getBodyInput().getHighStep() * _params._highStepGain;
                for ( const Foot& foot : _listFoot )
                {
                    const quaternion footRotation = pose.getModelRotation( foot._end );
                    // 든 발(애니메이션 발목이 디딘 높이보다 위)만 헤치는 정도만큼 더 든다 — 디딘 발은 그대로라 걸음 위상을 따로 읽지 않는다.
                    const float32 swing = MathUtil::max( foot._animatedModel._y - ( foot._referenceAnkleY + foot._legLift ), 0.0f );
                    const float32 raise = MathUtil::min( swing * stepGain, _params._maxRaise );
                    const float3  goal  = foot._animatedModel + float3{ 0.0f, foot._offset + lift + raise, 0.0f };
                    (void)RigIKSolver::solveTwoBone( pose, foot._root, foot._mid, foot._end, goal, nullptr, foot._solve, *context._pSpace );
                    quaternion aligned = footRotation;
                    if ( _params._bAlignToNormal && foot._bHit == SW_TRUE )
                    {
                        const quaternion tilt = quaternion::rotateTowards( quaternion::Identity, quaternion::fromToRotation( float3::UnitY, foot._normalModel ), _maxAlignAngle );
                        aligned               = ( tilt * footRotation ).normalized();
                    }
                    pose.setModelRotation( foot._end, aligned );
                }
                updateSoleGap( pose, lift - sink, context._deltaSeconds ); // 눌린 기준면에서 잰다
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                inoutListBone.push_back( _pelvis );
                for ( const Foot& foot : _listFoot )
                {
                    foot.appendBones( inoutListBone );
                }
            }

            void reset() override
            {
                _bPelvisInitialized  = SW_FALSE;
                _soleGapPeak         = 0.0f;
                _soleGapPeakPrevious = 0.0f;
                _soleGapPeakSeconds  = 0.0f;
                for ( Foot& foot : _listFoot )
                {
                    foot._bInitialized = SW_FALSE;
                }
            }

        protected:
            /**
             * @brief 출력: `pelvis_offset`(땅 보정으로 골반을 옮긴 높이, 미터 · 음수면 내림 · 굽 제외), `foot_lift`(골반 · 발에 더 올린 굽 높이, 미터),
             *        `foot_offset_<번호>`(`feet` 순서의 발 높이 보정), `ground_hits`(땅에 닿은 발 수), `leg_lift`(체형의 다리 길이로 골반을 옮긴 높이), `rest_leg_lift`(같은 비를 쉬는 자세 엉덩 높이에 건 값 — 흔들리지 않는다, 1인칭 눈높이),
             *        `sole_gap`(가장 낮은 발목 - (땅 + 레퍼런스 발목 높이 + 굽), 미터, 음수면 땅에 묻힘), `sole_gap_peak`(최근 1 ~ 2 초 `sole_gap` 절댓값의 최댓값으로 걷기 한 주기를 덮는다).
             */
            span<const RigOutputPin> getOutputPins() const override { return span<const RigOutputPin>{ kArrOutputPin.data(), kArrOutputPin.size() }; }

            bool readOutput( const RigOutputPinRef& ref, float32& outValue ) const override
            {
                if ( static_cast<OutputPin>( ref._pin ) == OutputPin::FootOffset )
                {
                    if ( ref._element >= _listFoot.size() )
                        return false;
                    outValue = _listFoot[ref._element]._outputOffset;
                    return true;
                }
                if ( ref._pin >= SW_COUNT_OF( _arrOutput ) )
                    return false;
                outValue = _arrOutput[ref._pin];
                return true;
            }

        private:
            /** @brief IK 뒤 가장 낮은 발목이 땅 + 레퍼런스 발목 높이 + 굽에서 얼마나 벗어났는지 재고, 두 칸(각 `kSoleGapPeakSeconds`)의 절댓값 최댓값을 굴립니다. */
            void updateSoleGap( RigPoseBuffer& pose, float32 lift, float32 deltaSeconds )
            {
                static constexpr Duration kSoleGapPeakSeconds = Duration::fromSeconds( 1 ); ///< 걷기 한 주기(약 1 초)를 덮는 칸 길이
                float32                   lowestGap           = 0.0f;
                for ( size_t index = 0; index < _listFoot.size(); ++index )
                {
                    const Foot&   foot   = _listFoot[index];
                    const float32 ground = foot._bHit == SW_TRUE ? foot._hitModel._y : 0.0f;
                    const float32 gap    = pose.getModelPosition( foot._end )._y - ( ground + foot._referenceAnkleY + lift );
                    lowestGap            = index == 0 ? gap : MathUtil::min( lowestGap, gap );
                }
                _soleGap = lowestGap;
                _soleGapPeakSeconds += deltaSeconds;
                if ( _soleGapPeakSeconds >= kSoleGapPeakSeconds.toSecondsFloat32() )
                {
                    _soleGapPeakPrevious = _soleGapPeak;
                    _soleGapPeak         = 0.0f;
                    _soleGapPeakSeconds  = 0.0f;
                }
                _soleGapPeak = MathUtil::max( _soleGapPeak, MathUtil::abs( _soleGap ) );
            }

            /** @brief 출력 핀 번호입니다(`readOutput` 이 받는 번호). */
            ENUM()
            enum class OutputPin : uint32
            {
                PelvisOffset,
                FootLift,
                GroundHits,
                LegLift,
                RestLegLift,
                SoleGap,
                SoleGapPeak,
                FootOffset,
                Count,
            };

            /** @brief 원소 없는 출력 핀의 게임 스레드 사본입니다(준비 단계가 지난 평가 값을 옮긴다). */
            float32& getOutputValue( OutputPin pin ) { return _arrOutput[static_cast<uint32>( pin )]; }

        private:
            static constexpr auto kArrOutputPin = makeKeyedEnumTable<OutputPin, RigOutputPin>( {
                {OutputPin::PelvisOffset,     { "pelvis_offset" }},
                {    OutputPin::FootLift,         { "foot_lift" }},
                {  OutputPin::GroundHits,       { "ground_hits" }},
                {     OutputPin::LegLift,          { "leg_lift" }},
                { OutputPin::RestLegLift,     { "rest_leg_lift" }},
                {     OutputPin::SoleGap,          { "sole_gap" }},
                { OutputPin::SoleGapPeak,     { "sole_gap_peak" }},
                {  OutputPin::FootOffset, { "foot_offset", true }},
            } );

            RigFootPlacementParams _params{};      ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            RigLimbSolveParams     _solveParams{}; ///< 같은 요소의 풀이 칸(묶을 때 발마다 `_solve` 로 옮긴다)
            struct Foot : RigIKNodesInternal::LimbBones
            {
                float3  _animatedModel{};
                float3  _hitModel{};
                float3  _normalModel{ 0.0f, 1.0f, 0.0f };
                float32 _offset{ 0.0f };
                float32 _outputOffset{ 0.0f };    ///< 게임 스레드 사본(준비 단계가 `_offset` 에서 옮긴다)
                float32 _referenceAnkleY{ 0.0f }; ///< 레퍼런스 포즈의 발목 높이(디딘 발이 땅 위에 있는 높이)
                float32 _referenceHipY{ 0.0f };   ///< 레퍼런스 포즈의 엉덩 관절 높이
                float32 _legLift{ 0.0f };         ///< 이번 평가에서 다리 길이 비가 이 발에 요구한 골반 높이 보정
                uint8   _bHit{ SW_FALSE };
                uint8   _bInitialized{ SW_FALSE };
            };

            vector<Foot> _listFoot{};
            /// 원소 없는 핀(`FootOffset` 앞 줄)의 게임 스레드 사본. `ground_hits` 는 땅에 닿은 발 수, `sole_gap_peak` 는 두 칸의 최댓값이다
            float32 _arrOutput[static_cast<uint32>( OutputPin::FootOffset )]{};
            float32 _maxAlignAngle{ 0.5f };
            float32 _modelPerWorld{ 1.0f }; ///< 월드 1 m 가 모델 공간에서 몇인지(준비 단계)
            float32 _pelvisOffset{ 0.0f };
            float32 _footLift{ 0.0f }; ///< 지난 평가가 건 굽 높이(몸 입력의 발 들림)
            float32 _legLift{ 0.0f };  ///< 지난 평가가 체형의 다리 길이로 골반에 더한 높이(발 평균)
            /// 쉬는 자세(레퍼런스 엉덩 높이)에서 같은 다리 길이 비가 요구하는 골반 높이(발 평균) — 클립의 골반 출렁임이 없어 흔들리지 않는다. 1인칭 눈높이가 읽는다
            float32 _restLegLift{ 0.0f };
            float32 _soleGap{ 0.0f };             ///< 지난 평가의 가장 낮은 발 틈(`updateSoleGap`)
            float32 _soleGapPeak{ 0.0f };         ///< 지금 칸의 `|_soleGap|` 최댓값
            float32 _soleGapPeakPrevious{ 0.0f }; ///< 앞 칸의 최댓값
            float32 _soleGapPeakSeconds{ 0.0f };  ///< 지금 칸이 흐른 시간
            uint32  _pelvis{ 0 };
            uint8   _bPelvisInitialized{ SW_FALSE };
        };

        /**
         * @brief 보폭 워핑(Stride Warping)입니다. 키는 `pelvis`, `feet`(`[{ "root", "mid", "end" }]`), `min_scale`, `max_scale`, `max_pelvis_drop` 이고 모두 필수입니다.
         * @details 재생 속도 매칭(`LocomotionSpeedUtil::computePlayRate`)이 범위에 막혀 남긴 몫을 보폭으로 맞춘다. 발마다 골반에서 이동 방향으로 떨어진 거리를
         *          배율만큼 늘리거나 줄이고(옆 성분은 그대로), 다리가 닿지 않으면 그만큼 골반을 내린 뒤(`max_pelvis_drop` 까지), 2 본 IK 로 발을 옮긴다.
         *          발의 모델 회전은 애니메이션 값을 지킨다. 배율과 방향은 게임이 프레임마다 조절 값으로 넣는다 — `stride_scale`
         *          (`LocomotionSpeedUtil::computeStrideScale`, `[min_scale, max_scale]` 로 자름), `direction_x`, `direction_z`(모델 공간 수평 이동 방향).
         *          배율이 1 이거나 방향이 없으면 포즈를 바꾸지 않는다. 언리얼 Stride Warping 노드(배율 · 골반 내리기)에 해당한다.
         */
        class RigStrideWarpingNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigStrideWarpingNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]          = reader.readProperties<RigStrideWarpingParams>(); // 골반 내림 >= 0 은 PROPERTY 가 본다
                _params                     = params;
                bOk                         = RigIKNodesInternal::parseLegs( reader, _params, _listFoot ) && bOk;
                const bool bScaleRangeValid = 0.0f < _params._minScale && _params._minScale <= _params._maxScale;
                if ( bOk && bScaleRangeValid == false )
                {
                    reader.fail( "'min_scale' must be above 0 and not above 'max_scale'" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._pelvis, _pelvis ) == false )
                    return false;
                for ( Foot& foot : _listFoot )
                {
                    if ( foot.bind( context ) == false )
                        return false;
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                const float32 scale           = MathUtil::clamp( _strideScale, _params._minScale, _params._maxScale );
                const float32 directionLength = MathUtil::sqrt( _directionX * _directionX + _directionZ * _directionZ );
                // 유한한 큰 방향도 제곱하면 무한대라 정규화가 NaN 이 된다.
                const bool bNoWarp = MathUtil::abs( scale - 1.0f ) <= MathUtil::kEpsilon || directionLength <= MathUtil::kEpsilon || MathUtil::isFinite( directionLength ) == false;
                if ( bNoWarp )
                    return;
                const float3   direction{ _directionX / directionLength, 0.0f, _directionZ / directionLength };
                RigPoseBuffer& pose   = *context._pPose;
                const float3   pelvis = pose.getModelPosition( _pelvis );

                // 1) 발 목표 — 골반에서 이동 방향으로 떨어진 거리만 배율만큼(옆 · 높이는 그대로).
                for ( Foot& foot : _listFoot )
                {
                    const float3  footPosition = pose.getModelPosition( foot._end );
                    const float32 along        = ( footPosition - pelvis ).dot( direction );
                    foot._goal                 = footPosition + direction * ( along * ( scale - 1.0f ) );
                    foot._rotation             = pose.getModelRotation( foot._end );
                }

                // 2) 골반 — 가장 멀리 뻗은 다리가 닿을 만큼 내린다.
                float32 drop = 0.0f;
                for ( const Foot& foot : _listFoot )
                {
                    // 다리 길이는 지금 포즈의 두 마디 길이 합이다 — 체형(본 비율)이 다리를 늘이고 줄이므로 레퍼런스 길이를 묶어 두지 않는다(2 본 IK 풀이와 같은 길이).
                    const float3  hip            = pose.getModelPosition( foot._root );
                    const float3  knee           = pose.getModelPosition( foot._mid );
                    const float3  ankle          = pose.getModelPosition( foot._end );
                    const float32 legLength      = ( knee - hip ).getLength() + ( ankle - knee ).getLength();
                    const float32 reach          = legLength * RigIKNodesInternal::kMaxLegExtension;
                    const float3  toGoal         = foot._goal - hip;
                    const float32 horizontalSq   = toGoal._x * toGoal._x + toGoal._z * toGoal._z;
                    const float32 reachHeightSq  = reach * reach - horizontalSq;
                    const float32 reachHeight    = reachHeightSq > 0.0f ? MathUtil::sqrt( reachHeightSq ) : 0.0f;
                    const float32 neededVertical = -toGoal._y; // 엉덩이가 발보다 높은 만큼이다
                    drop                         = MathUtil::max( drop, neededVertical - reachHeight );
                }
                drop = MathUtil::min( drop, _params._maxPelvisDrop );
                if ( drop > 0.0f )
                    pose.setModelPosition( _pelvis, pelvis - float3{ 0.0f, drop, 0.0f } );

                // 3) 발 — 2 본 IK 로 목표에 두고 애니메이션 발 회전을 지킨다.
                for ( const Foot& foot : _listFoot )
                {
                    (void)RigIKSolver::solveTwoBone( pose, foot._root, foot._mid, foot._end, foot._goal, nullptr, foot._solve, *context._pSpace );
                    pose.setModelRotation( foot._end, foot._rotation );
                }
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                inoutListBone.push_back( _pelvis );
                for ( const Foot& foot : _listFoot )
                {
                    foot.appendBones( inoutListBone );
                }
            }

        protected:
            bool applyControl( const hashed_string& control, float32 value ) override
            {
                // 게임이 프레임마다 넣으므로 이름은 한 번만 intern 한다.
                static const hashed_string kStrideScale( RigStrideWarpingParams::kStrideScaleControl );
                static const hashed_string kDirectionX( RigStrideWarpingParams::kDirectionXControl );
                static const hashed_string kDirectionZ( RigStrideWarpingParams::kDirectionZControl );
                if ( control == kStrideScale )
                    _strideScale = value;
                else if ( control == kDirectionX )
                    _directionX = value;
                else if ( control == kDirectionZ )
                    _directionZ = value;
                else
                    return false;
                return true;
            }

        private:
            RigStrideWarpingParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            struct Foot : RigIKNodesInternal::LimbBones
            {
                float3     _goal{};
                quaternion _rotation{};
            };

            vector<Foot> _listFoot{};
            float32      _strideScale{ 1.0f }; ///< 게임이 넣는 조절 값이다. 넣기 전에는 1(바꾸지 않음)이다
            float32      _directionX{ 0.0f };
            float32      _directionZ{ 1.0f }; ///< 넣기 전에는 모델 앞(+Z)이다
            uint32       _pelvis{ 0 };
        };

        /**
         * @brief 전신 IK 입니다. 골반을 효과기(손 · 발 사슬의 목표)들이 끄는 쪽으로 옮긴 뒤 사슬마다 FABRIK 으로 끝을 목표에 붙입니다.
         * @details 키는 `pelvis`, `chains`(`<item target="" weight="" match_rotation=""><bones><item>루트</item> … 끝</bones></item>` — weight 는 골반을 끄는 몫, 기본 1, 루트는 골반의 자손),
         *          `pelvis_iterations`(기본 4), `max_pelvis_offset`(애니메이션 골반에서 옮길 수 있는 거리, 미터, 필수), `iterations` · `tolerance`(사슬 FABRIK)입니다.
         *          골반 풀이: 반복마다 사슬 루트에서 목표까지가 사슬 길이를 넘는 만큼(닿지 않는 거리)을 목표 쪽 벡터로 모아 가중 평균만큼 골반을 옮긴다.
         *          발 가중치를 크게 두면 발이 골반을 붙잡고, 손이 멀리 닿으려 하면 그만큼 몸이 기운다(언리얼 Full Body IK 의 골반 효과기 · 사슬 강성 자리).
         *          회전 제한 · 척추 굽힘은 하지 않는다(필요하면 사슬에 척추 본을 넣는다).
         */
        class RigFullBodyIKNode final : public RigNode
        {
        public:
            unique_ptr<RigNode> clone() const override { return make_unique<RigFullBodyIKNode>( *this ); }

            [[nodiscard]] bool parse( RigXMLReader& reader ) override
            {

                auto [params, bOk]        = reader.readProperties<RigFullBodyIKParams>(); // 골반 오프셋 >= 0 은 PROPERTY 가 본다
                _params                   = params;
                _settings._iterationCount = _params._iterations;
                _settings._tolerance      = _params._tolerance;
                const RigXMLList chains   = reader.readArray( _params, _params._listChain, Requirement::Required );
                for ( size_t index = 0; bOk && chains.isValid() && index < chains.size(); ++index )
                {
                    RigXMLReader chainReader( chains.at( index ), reader.getIssues() );
                    auto [chainParams, bChainRead] = chainReader.readProperties<RigFullBodyChainParams>();
                    Chain chain{};
                    bOk                   = chainReader.readNameList( chainParams, chainParams._listBone, Requirement::Required ) && bChainRead;
                    bOk                   = chainReader.finish() && bOk;
                    chain._listBoneName   = chainParams._listBone;
                    chain._targetName     = chainParams._target;
                    chain._pelvisWeight   = chainParams._weight;
                    chain._bMatchRotation = chainParams._bMatchRotation ? SW_TRUE : SW_FALSE;
                    if ( bOk && chain._listBoneName.size() < 2 )
                    {
                        reader.fail( "each chain needs at least two 'bones'" );
                        return false;
                    }
                    if ( bOk && chain._listBoneName.size() > RigIKSolver::kMaxChainBone )
                    {
                        reader.fail( "a chain has more 'bones' than a FABRIK chain holds (RigIKSolver::kMaxChainBone)" );
                        return false;
                    }
                    _listChain.push_back( std::move( chain ) );
                }
                if ( bOk && _listChain.empty() )
                {
                    reader.fail( "'chains' must not be empty" );
                    return false;
                }
                return bOk && reader.isOk();
            }

            [[nodiscard]] bool bind( const RigBindContext& context ) override
            {
                if ( context.findBone( _params._pelvis, _pelvis ) == false )
                    return false;
                for ( Chain& chain : _listChain )
                {
                    if ( context.findBones( chain._listBoneName, chain._listBone, true ) == false || context.tryGetTarget( chain._targetName, chain._target ) == false )
                        return false;
                    // 골반을 옮겨 사슬 루트가 따라와야 한다 — 루트가 골반의 자손이 아니면 골반 풀이가 그 사슬에 닿지 않는다.
                    if ( context._pSkeleton->hasAncestor( chain._listBone[0], _pelvis ) == false )
                    {
                        SW_LOG_ERROR_ID( "RigIKNodes.RigFullBodyIKChainMust", "Rig '%#': FullBodyIK chain '%#' must start below pelvis '%#'", context._label, chain._listBoneName[0].c_str(), _params._pelvis.c_str() );
                        return false;
                    }
                }
                return true;
            }

            void evaluate( RigEvaluateContext& context ) override
            {
                RigPoseBuffer& pose = *context._pPose;
                // 사슬 길이는 지금 포즈의 마디 길이 합이다(애니메이션 스케일을 따른다).
                for ( Chain& chain : _listChain )
                {
                    chain._length = 0.0f;
                    for ( size_t index = 1; index < chain._listBone.size(); ++index )
                    {
                        chain._length += ( pose.getModelPosition( chain._listBone[index] ) - pose.getModelPosition( chain._listBone[index - 1] ) ).getLength();
                    }
                }
                const float3 animatedPelvis = pose.getModelPosition( _pelvis );
                for ( uint32 iteration = 0; iteration < _params._pelvisIterations; ++iteration )
                {
                    float3  pull{};
                    float32 weightSum = 0.0f;
                    for ( Chain& chain : _listChain )
                    {
                        chain._bHasTarget = context._pInstance->tryResolveTarget( chain._target, pose, chain._targetPose ) ? SW_TRUE : SW_FALSE;
                        if ( chain._bHasTarget == SW_FALSE )
                            continue;
                        const float3  toTarget = context._pSpace->projectVector( chain._targetPose._position - pose.getModelPosition( chain._listBone[0] ) );
                        const float32 distance = toTarget.getLength();
                        const float32 shortBy  = distance - chain._length;
                        if ( shortBy > 0.0f && distance > MathUtil::kEpsilon )
                            pull += toTarget * ( shortBy / distance * chain._pelvisWeight );
                        weightSum += chain._pelvisWeight;
                    }
                    if ( weightSum <= 0.0f )
                        break;
                    const float3 step = pull / weightSum;
                    if ( step.getLength() <= _settings._tolerance )
                        break;
                    float3        offset       = pose.getModelPosition( _pelvis ) + step - animatedPelvis;
                    const float32 offsetLength = offset.getLength();
                    if ( offsetLength > _params._maxPelvisOffset )
                        offset = offset * ( _params._maxPelvisOffset / offsetLength );
                    pose.setModelPosition( _pelvis, animatedPelvis + offset );
                }
                for ( Chain& chain : _listChain )
                {
                    if ( context._pInstance->tryResolveTarget( chain._target, pose, chain._targetPose ) == false )
                        continue;
                    (void)RigIKSolver::solveFABRIK( pose, chain._listBone, chain._targetPose._position, span<const RigJointLimit>{}, _settings, *context._pSpace );
                    if ( chain._bMatchRotation == SW_TRUE )
                        pose.setModelRotation( chain._listBone.back(), chain._targetPose._rotation );
                }
            }

            void collectWrittenBones( vector<uint32>& inoutListBone ) const override
            {
                inoutListBone.push_back( _pelvis );
                for ( const Chain& chain : _listChain )
                {
                    inoutListBone.insert( inoutListBone.end(), chain._listBone.begin(), chain._listBone.end() );
                }
            }

        private:
            RigFullBodyIKParams _params{}; ///< 파일 키 · 기본값 · 범위(RigNodeParams.h)
            struct Chain
            {
                vector<hashed_string> _listBoneName{};
                vector<uint32>        _listBone{};
                hashed_string         _targetName{};
                RigidTransform        _targetPose{};
                float32               _pelvisWeight{ 1.0f };
                float32               _length{ 0.0f };
                uint32                _target{ 0 };
                uint8                 _bMatchRotation{ SW_FALSE };
                uint8                 _bHasTarget{ SW_FALSE };
            };

            vector<Chain>    _listChain{};
            RigChainSettings _settings{};
            uint32           _pelvis{ 0 };
        };
    } // namespace

    bool RigIKNodes::registerNodes( RigNodeRegistrySubsystem& registry )
    {
        static constexpr RigNodeType kArrType[] = {
            { "TwoBoneIK", &RigNodeType::create<RigTwoBoneIKNode>, R"(<item root="{bone2}" mid="{bone1}" end="{bone}" target="{target}" />)" },
            { "FABRIKChain", &RigNodeType::create<RigChainIKNode, true>, R"(<item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item>)" },
            { "CCDChain", &RigNodeType::create<RigChainIKNode, false>, R"(<item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item>)" },
            { "Aim", &RigNodeType::create<RigAimNode>, R"(<item bone="{bone}" target="{target}" />)" },
            { "FootPlacement", &RigNodeType::create<RigFootPlacementNode>, R"(<item pelvis="{bone3}"><feet><item root="{bone2}" mid="{bone1}" end="{bone}" /></feet></item>)" },
            { "StrideWarping", &RigNodeType::create<RigStrideWarpingNode>, R"(<item pelvis="{bone3}" min_scale="0.5" max_scale="1.5" max_pelvis_drop="0.2"><feet><item root="{bone2}" mid="{bone1}" end="{bone}" /></feet></item>)" },
            { "FullBodyIK", &RigNodeType::create<RigFullBodyIKNode>, R"(<item pelvis="{bone3}" max_pelvis_offset="0.2"><chains><item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item></chains></item>)" },
        };
        return registry.registerNodes( kArrType );
    }

    bool RigConstraintNodes::registerNodes( RigNodeRegistrySubsystem& registry )
    {
        static constexpr RigNodeType kArrType[] = {
            { "CopyTransform", &RigNodeType::create<RigCopyTransformNode, RigCopyTransformNode::Mode::CopyTransform>, R"(<item bone="{bone}" target="{target}" />)" },
            { "Position", &RigNodeType::create<RigCopyTransformNode, RigCopyTransformNode::Mode::Position>, R"(<item bone="{bone}" target="{target}" />)" },
            { "Rotation", &RigNodeType::create<RigCopyTransformNode, RigCopyTransformNode::Mode::Rotation>, R"(<item bone="{bone}" target="{target}" />)" },
            { "ParentSwitch", &RigNodeType::create<RigParentSwitchNode>, R"(<item bone="{bone}"><parents><item>{target}</item></parents></item>)" },
            { "Distance", &RigNodeType::create<RigDistanceNode>, R"(<item bone="{bone}" target="{target}" max="1" />)" },
            { "LimitRotation", &RigNodeType::create<RigLimitRotationNode>, R"(<item bone="{bone}" min_degrees="-45,-45,-45" max_degrees="45,45,45" />)" },
            { "TwistDistribution", &RigNodeType::create<RigTwistDistributionNode>, R"(<item source="{bone}"><bones><item bone="{bone1}" weight="0.5" /></bones></item>)" },
            { "ScaleBone", &RigNodeType::create<RigScaleBoneNode>, R"(<item bone="{bone}" scale="1,1,1" />)" },
        };
        return registry.registerNodes( kArrType );
    }

    bool RigSecondaryNodes::registerNodes( RigNodeRegistrySubsystem& registry )
    {
        static constexpr RigNodeType kArrType[] = {
            {"SpringChain", &RigNodeType::create<RigSpringChainNode>,               R"(<item><bones><item>{bone1}</item><item>{bone}</item></bones></item>)"},
            { "PoseDriver",  &RigNodeType::create<RigPoseDriverNode>, R"(<item driver="{bone}"><poses><item name="Pose" rotation="0,0,0" /></poses></item>)"},
        };
        return registry.registerNodes( kArrType );
    }
} // namespace sw

#include "RigIKNodes.cpp.gen.inl"
