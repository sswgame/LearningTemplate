/**
 * @file SurfaceReactionWatches.cpp
 * @brief 표면 반응(`SurfaceReactionSubsystem`)의 자동화 감시 값입니다 — 반응 데칼(탄흔 · 충돌 자국)의 세운 수 · 살아 있는 수 · 마지막 데칼이 면에 선 각 오차,
 *        잡은 반복 소리(끌림 · 구름) 수, 마지막에 낸 반응 소리.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Environment/SurfaceReaction/SurfaceReactionSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSurfaceReactionWatchField{};
        template <>
        constexpr PrivateField<&SurfaceReactionSubsystem::_pResolver> kSurfaceReactionWatchField<struct Resolver>{};
        template <>
        constexpr PrivateField<&SurfaceReactionSubsystem::_listDecal> kSurfaceReactionWatchField<struct Decals>{};
        template <>
        constexpr PrivateField<&SurfaceReactionSubsystem::_lastReactionSound> kSurfaceReactionWatchField<struct LastReactionSound>{};
        template <>
        constexpr PrivateField<&SurfaceReactionSubsystem::_decalSpawnedCount> kSurfaceReactionWatchField<struct DecalSpawnedCount>{};

        struct SurfaceReactionWatchesInternal
        {
            static constexpr float32 kProbeLength = 0.1f; ///< 데칼 자리에서 위 축으로 띄운 뒤 되쏘는 거리(m). 면 앞의 다른 물체를 맞히지 않을 만큼 짧다

            /**
             * @brief 감시 값 `Decal.HitAngleError` 입니다. 마지막 반응 데칼의 위 축(살아 있는 데칼의 월드 행렬)과 그 자리 면의 법선 사이 각(도)입니다.
             * @details 면의 법선은 데칼을 세운 쪽이 넘긴 값을 쓰지 않고 물리 씬에 다시 쏜 광선(위 축으로 `kProbeLength` 띄운 자리에서 아래로)에서 얻는다. 맞음 법선을 잘못 구해
             *          데칼과 넘긴 법선이 함께 틀려도 오차가 난다. 데칼이 없거나 사라졌거나 광선이 면에 닿지 않으면 값이 없다.
             */
            [[nodiscard]] static bool tryGetDecalAngleError( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceReactionSubsystem* const pReaction = query.findSceneSubsystem<SurfaceReactionSubsystem>();
                if ( pReaction == nullptr )
                    return false;
                const vector<GameObjectHandle>& listDecal = kSurfaceReactionWatchField<Decals>.read( *pReaction );
                const GameObject* const         pDecal    = listDecal.empty() ? nullptr : query._pManager->resolveGameObject( listDecal.back() );
                const SceneComponent* const     pScene    = pDecal != nullptr ? pDecal->getPrimarySceneComponent() : nullptr;
                if ( pScene == nullptr )
                {
                    outValue.setText( "no reaction decal alive" );
                    return false;
                }
                const float4x4               world    = pScene->getWorldMatrix();
                const float3                 origin   = pScene->getWorldPosition();
                const float3                 up       = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, world );
                const IPhysicsScene3D* const pPhysics = query._pManager->getSubsystem<ScenePhysicsSubsystem>().findScene3D();
                if ( pPhysics == nullptr || up.getLengthSquared() <= MathUtil::kEpsilon )
                {
                    outValue.setText( pPhysics == nullptr ? "the scene has no 3D physics" : "the decal has no up axis" );
                    return false;
                }
                const float3     upUnit = float3{ up }.normalized();
                PhysicsCastHit3D hit;
                // 데칼은 어느 층의 바디에든 붙는다 — 붙은 면을 그대로 다시 찾는다
                if ( pPhysics->raycast( origin + upUnit * kProbeLength, upUnit * -1.0f, kProbeLength * 2.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) == false )
                {
                    outValue.setText( "no surface under the last decal" );
                    return false;
                }
                outValue.setNumber( MathUtil::toDegree( MathUtil::acos( upUnit.dot( float3{ hit._normal }.normalized() ) ) ) );
                return true;
            }

            /** @brief 감시 값 `Decal.HitActive` 입니다. 지금 살아 있는 반응 데칼 수이고, 수명 · 비로 스스로 사라진 것과 상한으로 지운 것은 빠진다. */
            [[nodiscard]] static bool tryGetActiveDecalCount( const GameObjectManager* pManager, float64& outValue )
            {
                const SurfaceReactionSubsystem* const pReaction = ISceneSubsystem::findSceneSubsystem<SurfaceReactionSubsystem>( pManager );
                if ( pReaction == nullptr )
                    return false;
                uint32 count = 0;
                for ( const GameObjectHandle& handle : kSurfaceReactionWatchField<Decals>.read( *pReaction ) )
                {
                    count += pManager->resolveGameObject( handle ) != nullptr ? 1u : 0u;
                }
                outValue = static_cast<float64>( count );
                return true;
            }

            /** @brief 감시 값 `Surface.ReactionLoops` 입니다. 지금 잡은 반복 소리 수이고, 해석기가 없는 씬(엔진 설정 없음)은 0 입니다. */
            [[nodiscard]] static bool tryGetLoopCount( const GameObjectManager* pManager, float64& outValue )
            {
                const SurfaceReactionSubsystem* const pReaction = ISceneSubsystem::findSceneSubsystem<SurfaceReactionSubsystem>( pManager );
                if ( pReaction == nullptr )
                    return false;
                const unique_ptr<RigidBodyReactionResolver>& pResolver = kSurfaceReactionWatchField<Resolver>.read( *pReaction );
                outValue                                               = pResolver != nullptr ? static_cast<float64>( pResolver->getLoopCount() ) : 0.0;
                return true;
            }

            /** @brief 감시 값 `Surface.LastReaction` 입니다. 마지막에 낸 반응 소리(충돌 · 반복 시작)의 이벤트 이름이고, 낸 적이 없으면 "none" 입니다. */
            [[nodiscard]] static bool tryGetLastReaction( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceReactionSubsystem* const pReaction = query.findSceneSubsystem<SurfaceReactionSubsystem>();
                if ( pReaction == nullptr )
                    return false;
                const hashed_string& sound = kSurfaceReactionWatchField<LastReactionSound>.read( *pReaction );
                outValue.setText( sound.empty() ? "none" : sound.c_str() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( decalHitSpawned, "Decal.HitSpawned", "Reaction decals (bullet holes, impact scuffs) spawned in the scene so far", &AutomationWatchUtil::tryGetSceneSubsystemField<&kSurfaceReactionWatchField<DecalSpawnedCount>>, DrawnFrame );
    SW_AUTOMATION_WATCH( decalHitActive, "Decal.HitActive", "Reaction decals alive now (lifetime and the cap remove them)", &SurfaceReactionWatchesInternal::tryGetActiveDecalCount, DrawnFrame );
    SW_AUTOMATION_QUERY_WATCH( decalHitAngleError, "Decal.HitAngleError", "Angle (degrees) between the last reaction decal's up axis and the normal a physics ray finds on the surface under it",
                               &SurfaceReactionWatchesInternal::tryGetDecalAngleError, false, false, DrawnFrame );
    SW_AUTOMATION_WATCH( surfaceReactionLoops, "Surface.ReactionLoops", "Slide and roll loop voices held now", &SurfaceReactionWatchesInternal::tryGetLoopCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( surfaceLastReaction, "Surface.LastReaction", "Audio event of the last impact or loop start the surface reactions played (none before the first)",
                               &SurfaceReactionWatchesInternal::tryGetLastReaction, false, false, Simulation );
} // namespace sw
