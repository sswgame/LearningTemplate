/**
 * @file AnimationWatches.cpp
 * @brief 애니메이션 시스템의 자동화 감시 값입니다(`Animation.*`) — 군중 공유(`AnimationCrowd`)가 유닛을 어떻게 나눴는지 시나리오가 단언합니다. 프로파일 카운터
 *        `GT.Animation.crowd*Units` 와 같은 값입니다.
 *        `Animation.BoneX` · `BoneY` 는 대상 오브젝트의 본 하나의 월드 X · Y 입니다(포즈 노드 `Mirror` 가 좌우를 뒤집었는지, 풀에서 다시 꺼낸 몸이 서 있는지 본다). `Animation.MorphWeight` 는 모프 타깃 하나의 가중치입니다. `Animation.State` 는 대상 애니메이터의 현재 상태입니다.
 *        개발 명령 `face.expression` · `face.speak` 는 얼굴(`FacialAnimationComponent`)의 표정 · 말하기를 건다(배포 구성은 등록하지 않는다 — `SW_DEV_COMMAND`).
 *        `Rig.Output` 은 대상 오브젝트 리그의 노드 출력(`key` = `<노드>.<출력>`, 예: `Feet.foot_offset_0`)이다. 노드 출력은 `RigNode::getOutputValue` 가 정하고(발 디딤의 `pelvis_offset` · `foot_offset_<번호>` · `ground_hits`),
 *        게임마다 감시 값을 따로 두지 않고 이 하나로 읽는다. 소켓 부품 풀(`SocketPartPoolSubsystem.*`)은 시나리오만 읽는 값이라 풀 TU 대신 여기 둔다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"
#include "Dev/Tools/Diagnostics/AnimationDebugText.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/FacialAnimationComponent.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Scene/AnimationDebugState.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAnimationWatchField{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_activeMeshCount> kAnimationWatchField<struct ActiveMeshCount>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_poseEvaluatedMeshCount> kAnimationWatchField<struct PoseEvaluatedMeshCount>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::_poseEvaluatedBoneCount> kAnimationWatchField<struct PoseEvaluatedBoneCount>{};
        template <>
        constexpr PrivateField<&AnimationSubsystem::LODBudget::_expectedEvaluationMicroseconds> kAnimationWatchField<struct ExpectedEvaluation>{};
        template <>
        constexpr PrivateField<&SocketPartPoolSubsystem::_takeHitCount> kAnimationWatchField<struct SocketPartTakeHitCount>{};
        template <>
        constexpr PrivateField<&SocketPartPoolSubsystem::_takeMissCount> kAnimationWatchField<struct SocketPartTakeMissCount>{};
        template <>
        constexpr PrivateField<&SocketPartPoolSubsystem::_storedCount> kAnimationWatchField<struct SocketPartStoredCount>{};

        struct AnimationWatchesInternal
        {
            /** @brief HUD 섹션 순서 — 물리(50) 바로 아래다. */
            static constexpr int32 kSectionOrder = 52;

            /** @brief 지난 프레임에 일한 유닛 가운데 군중 방식이 @p kMode 인 수를 담습니다. 씬이 없으면 false 입니다. */
            template <AnimationCrowdMode kMode>
            [[nodiscard]] static bool tryGetCrowdModeCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getSubsystem<AnimationSubsystem>().getCrowdModeCount( kMode ) );
                return true;
            }

            /** @brief `Rig.Output` 의 몸통입니다. 대상 · 리그 · 키 모양(`노드.출력`) · 노드 출력 중 하나가 없으면 까닭을 적고 false 입니다. */
            [[nodiscard]] static bool tryGetRigOutput( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const PoseModifierComponent* pRig = query.findTargetComponent<PoseModifierComponent>( outValue );
                if ( pRig == nullptr )
                    return false;
                string_view nodeName;
                string_view outputName;
                const bool  bTwoNames = StringUtil::trySplitOnce( query._key, '.', nodeName, outputName ) && nodeName.empty() == false && outputName.empty() == false;
                if ( bTwoNames == false )
                {
                    outValue.setText( "key must be '<node>.<output>'" );
                    return false;
                }
                float32 value = 0.0f;
                if ( pRig->tryGetNodeOutputValue( hashed_string( nodeName ), hashed_string( outputName ), value ) == false )
                {
                    outValue.setText( pRig->isRigReady() ? query.describeMissing( "that rig node output" ) : query.describeMissing( "a bound rig" ) );
                    return false;
                }
                outValue.setNumber( value );
                return true;
            }

            /** @brief `Rig.SlotWeight` 의 몸통입니다. 대상 리그에서 슬롯 `key` 의 가중치입니다(시퀀서의 리그 슬롯 트랙이 정한다. 정하지 않은 슬롯은 1). */
            [[nodiscard]] static bool tryGetRigSlotWeight( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const PoseModifierComponent* pRig = query.findTargetComponent<PoseModifierComponent>( outValue );
                if ( pRig == nullptr )
                    return false;
                outValue.setNumber( pRig->getSlotWeight( hashed_string( query._key ) ) );
                return true;
            }

            /** @brief 씬의 애니메이터마다 블렌드 스페이스가 지금 샘플하는 표본 수를 더합니다. 부하 시나리오가 파라미터가 표본 위가 아니라 삼각형 안에 있는지 본다. */
            [[nodiscard]] static bool tryGetBlendSpaceActiveSamples( const SceneIterationKey& key, const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 active = 0;
                pManager->forEachComponentOfType<SkeletalAnimatorComponent>( key, [&active]( const SkeletalAnimatorComponent* pAnimator )
                { active += pAnimator->countActiveBlendSpaceSamples(); } );
                outValue = static_cast<float64>( active );
                return true;
            }

            /** @brief 질의 감시 값 `Animation.BoneX` · `BoneY` 입니다. 대상 오브젝트의 스켈레탈 메시에서 본 `key` 의 월드 자리 한 축(m)입니다(지난 포즈의 모델 공간 × 유닛의 월드). */
            template <float32 float3::* kAxis>
            [[nodiscard]] static bool tryGetBoneAxis( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SkeletalMeshComponent* pMesh = query.findTargetComponent<SkeletalMeshComponent>( outValue );
                if ( pMesh == nullptr )
                    return false;
                float4x4 boneModel;
                if ( pMesh->tryGetBoneModelTransform( hashed_string( query._key ), boneModel ) == false )
                {
                    outValue.setText( query.describeMissing( "bone" ) );
                    return false;
                }
                // 행 벡터 규약 — 월드 = 모델 × 유닛 월드.
                outValue.setNumber( ( boneModel * pMesh->getWorldMatrix() ).getTranslation().*kAxis );
                return true;
            }

            /** @brief 질의 감시 값 `Animation.MorphWeight` 입니다. 대상 오브젝트가 그리는 메시의 모프 타깃 `key` 의 지난 프레임 가중치입니다(표정 · 비즘 · 커브가 더해진 값). */
            [[nodiscard]] static bool tryGetMorphWeight( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SkeletalMeshComponent* pMesh = query.findTargetComponent<SkeletalMeshComponent>( outValue );
                if ( pMesh == nullptr )
                    return false;
                const optional<uint32> targetIndex = pMesh->findMorphTargetIndex( hashed_string( query._key ) );
                if ( targetIndex.has_value() == false || *targetIndex >= pMesh->getMorphWeights().size() )
                {
                    outValue.setText( query.describeMissing( "morph target" ) );
                    return false;
                }
                outValue.setNumber( pMesh->getMorphWeights()[*targetIndex] );
                return true;
            }

            /** @brief `face.expression <object> <expression> <weight>` — 얼굴의 표정 가중치를 정합니다. */
            static DevCommandResult runExpression( const vector<string>& listArgument )
            {
                float32 weight = 0.0f;
                if ( StringUtil::parseFloat( listArgument[2], weight ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<FacialAnimationComponent*> face = AutomationTarget::findComponentInActiveScene<FacialAnimationComponent>( listArgument[0] );
                if ( face.has_value() == false )
                    return DevCommandFailure::make( face.error() );
                FacialAnimationComponent* const pFace = *face;
                if ( pFace->setExpressionWeight( hashed_string( listArgument[1] ), weight ) == false )
                    return DevCommandFailure::makeFormat( "face.expression: '%#' has no expression '%#'", listArgument[0], listArgument[1] );
                return DevCommandReply::okFormat( "face.expression %# %# %#", listArgument[0], listArgument[1], weight );
            }

            /** @brief `face.speak <object> <audio>` — 얼굴이 음성(비즘 트랙, 없으면 진폭)을 말합니다. */
            static DevCommandResult runSpeak( const vector<string>& listArgument )
            {
                const expected<FacialAnimationComponent*> face = AutomationTarget::findComponentInActiveScene<FacialAnimationComponent>( listArgument[0] );
                if ( face.has_value() == false )
                    return DevCommandFailure::make( face.error() );
                const expected<string, DevCommandFailure> audioPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[1] );
                if ( audioPath.has_value() == false )
                    return DevCommandFailure::make( audioPath.error() );
                FacialAnimationComponent* const pFace     = *face;
                const bool                      bSpeaking = pFace->speak( AssetID{ *audioPath } );
                return DevCommandReply::okOrFailureFormat( bSpeaking, "face.speak %#: %#", listArgument[0], bSpeaking ? "speaking" : "refused (see the log)" );
            }

            /** @brief 질의 감시 값 `Animation.State` 입니다. 대상 오브젝트의 애니메이터가 지금 재생하는 상태(클립) 이름입니다. */
            [[nodiscard]] static bool tryGetState( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SkeletalAnimatorComponent* pAnimator = query.findTargetComponent<SkeletalAnimatorComponent>( outValue );
                if ( pAnimator == nullptr )
                    return false;
                outValue.setText( pAnimator->getCurrentStateName().c_str() );
                return true;
            }

            /**
             * @brief 대상(`debug.target`) 애니메이터의 층(몸 부위)마다 한 줄씩 — 가중치, 본 마스크, 섞이는 클립, 섞임 진행입니다.
             * @details 되감기 기록을 켜지 않아도 게임이 도는 중에 지금 값이 보인다. 범주가 꺼져 있으면 모으지 않는다.
             */
            static void writeLayerLines( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
            {
                const SkeletalAnimatorComponent* pAnimator = GameplayDebugTarget::findTargetOrLowestIDComponent<SkeletalAnimatorComponent>( writer.getSceneIterationKey(), manager );
                GameplayDebugTarget::addTargetLine( writer, pAnimator, "no skeletal animator" );
                const SkeletalMeshComponent* pMesh = pAnimator != nullptr ? pAnimator->getOwner().getComponent<SkeletalMeshComponent>() : nullptr;
                if ( pMesh == nullptr )
                    return;
                AnimationDebugState state;
                pMesh->collectDebugState( state );
                for ( const AnimationDebugLayer& layer : state._listLayer )
                {
                    writer.addLineFormat( layer._name.c_str(), "%.2f [%#] %# %#", static_cast<float64>( layer._weight ), layer._mask.empty() ? "all bones" : layer._mask.c_str(),
                                          AnimationDebugText::makeClipText( layer ).c_str(), AnimationDebugText::makeTransitionText( layer ).c_str() );
                }
            }

            /** @brief 디버그 HUD 범주 `animation` — 대상의 층별 재생, 군중 묶음, 예산이 예상한 평가 비용입니다(감시 값 `Animation.*` 이 아래에 붙는다). */
            static void writeSection( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "animation", "no active scene" );
                    return;
                }
                writeLayerLines( writer, *pManager );
                const AnimationSubsystem& animation = pManager->getSubsystem<AnimationSubsystem>();
                uint32                    visibleMemberCount{ 0 };
                for ( const unique_ptr<AnimationCrowdBucket>& pBucket : animation.getCrowd().getBuckets() )
                {
                    visibleMemberCount += pBucket->getVisibleMemberCount();
                }
                writer.addLineFormat( "crowd buckets", "%# (%# evaluated, %# visible members)", static_cast<uint32>( animation.getCrowd().getBuckets().size() ), animation.getCrowd().getEvaluatedBucketCount(),
                                      visibleMemberCount );
                writer.addLineFormat( "expected evaluation", "%.0f us", static_cast<float64>( kAnimationWatchField<ExpectedEvaluation>.read( animation.getLODBudget() ) ) );
            }
        };
    } // namespace

    SW_DEBUG_HUD_CATEGORY( animation, "animation", "Animation (layers, crowd, budget)", AnimationWatchesInternal::kSectionOrder, DebugHUDSectionFlag::None, &AnimationWatchesInternal::writeSection, nullptr, "Animation" );
    SW_AUTOMATION_WATCH( animationCrowdSharedMeshes, "Animation.CrowdSharedMeshes", "Units that shared a crowd bucket's pose last frame",
                         &AnimationWatchesInternal::tryGetCrowdModeCount<AnimationCrowdMode::Shared>, DrawnFrame );
    SW_AUTOMATION_WATCH( animationCrowdSoloMeshes, "Animation.CrowdSoloMeshes", "Crowd-sharing meshes that evaluated alone last frame (a state that cannot be shared)",
                         &AnimationWatchesInternal::tryGetCrowdModeCount<AnimationCrowdMode::Solo>, DrawnFrame );
    SW_AUTOMATION_WATCH( animationCrowdVertexAnimationMeshes, "Animation.CrowdVertexAnimationMeshes", "Units drawn with vertex animation last frame (very far crowd meshes)",
                         &AnimationWatchesInternal::tryGetCrowdModeCount<AnimationCrowdMode::VertexAnimation>, DrawnFrame );
    SW_AUTOMATION_WATCH( animationActiveUnits, "Animation.ActiveSkeletalMeshes", "Skeletal meshes that worked last frame (not resting)", &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<ActiveMeshCount>>, Simulation );
    SW_AUTOMATION_WATCH( animationPoseEvaluatedUnits, "Animation.PoseEvaluatedSkeletalMeshes", "Skeletal meshes that built their own pose last frame (crowd-shared meshes do not)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<PoseEvaluatedMeshCount>>, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( animationBoneX, "Animation.BoneX", "World X of the bone named key on the target object's skeletal mesh (m)", &AnimationWatchesInternal::tryGetBoneAxis<&float3::_x>, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( animationBoneY, "Animation.BoneY", "World Y of the bone named key on the target object's skeletal mesh (m)", &AnimationWatchesInternal::tryGetBoneAxis<&float3::_y>, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( animationMorphWeight, "Animation.MorphWeight", "Weight of the morph target named key on the target object's skeletal mesh", &AnimationWatchesInternal::tryGetMorphWeight, true, true, Simulation );
    SW_DEV_COMMAND( FaceExpression, "face.expression", "face.expression <object> <expression> <weight>", "Set an expression weight of a named object's face", &AnimationWatchesInternal::runExpression );
    SW_DEV_COMMAND( FaceSpeak, "face.speak", "face.speak <object> <audio>", "Make a named object's face speak a voice asset", &AnimationWatchesInternal::runSpeak );
    SW_AUTOMATION_QUERY_WATCH( animationState, "Animation.State", "State (or clip) the target object's skeletal animator plays now", &AnimationWatchesInternal::tryGetState, true, false, Simulation );
    SW_AUTOMATION_WATCH( animationEvaluatedBones, "Animation.EvaluatedBones", "Bones the meshes that built their own pose evaluated last frame (bone LOD skips the rest)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<PoseEvaluatedBoneCount>>, DrawnFrame );
    SW_AUTOMATION_WATCH( animationSkeletalMeshes, "Animation.SkeletalMeshes", "Skeletal meshes registered with the scene's animation system", &AutomationWatchUtil::tryGetSceneSubsystemValue<&AnimationSubsystem::getSkeletalMeshCount>, Simulation );
    SW_AUTOMATION_WATCH( animationBlendSpaceActiveSamples, "Animation.BlendSpaceActiveSamples",
                         "Blend space samples the playing states of the scene's animators sample now (a 2D triangulation uses at most three each)",
                         &AnimationWatchesInternal::tryGetBlendSpaceActiveSamples, Simulation );

    SW_AUTOMATION_QUERY_WATCH( rigOutput, "Rig.Output", "Output named key ('<node>.<output>') of the rig node on target, from the last evaluation", &AnimationWatchesInternal::tryGetRigOutput, true,
                               true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( rigSlotWeight, "Rig.SlotWeight", "Weight of the rig slot named key on target (sequencer rig slot tracks set it, 1 when unset)", &AnimationWatchesInternal::tryGetRigSlotWeight, true, true,
                               Simulation );

    SW_AUTOMATION_WATCH( socketPartPoolTakeHits, "SocketPartPoolSubsystem.TakeHits", "Appearance parts the socket part pool handed out from rest (cumulative)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<SocketPartTakeHitCount>>, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolTakeMisses, "SocketPartPoolSubsystem.TakeMisses", "Appearance part requests the socket part pool could not serve (the part was spawned new, cumulative)",
                         &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<SocketPartTakeMissCount>>, Simulation );
    SW_AUTOMATION_WATCH( socketPartPoolStored, "SocketPartPoolSubsystem.Stored", "Appearance parts the socket part pool took in to rest (cumulative)", &AutomationWatchUtil::tryGetSceneSubsystemField<&kAnimationWatchField<SocketPartStoredCount>>, Simulation );
} // namespace sw
