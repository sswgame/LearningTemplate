#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `object.replace` · `object.spawn` 의 칸입니다. */
    REFLECT()
    struct ObjectPrefabParams
    {
        REFLECT_BODY();

        /** @brief 스폰할 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). 글 칸이었을 때는 같은 이름의 참조 칸(`prefab`)과 GUID 이전 도구가 가르지 못했다. */
        PROPERTY( Required, Tooltip = "Prefab spawned at the target's position (*.prefab.xml)" )
        AssetRef<PrefabAsset> _prefab{};
    };

    /** @brief `object.teleport` 의 칸입니다. */
    REFLECT()
    struct ObjectTeleportParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Object name whose position the target moves to (checkpoint, portal exit, key home)" )
        hashed_string _to{};
    };

    namespace
    {
        struct ObjectGameActionsInternal
        {
            /** @brief 대상과 그 매니저입니다. 오브젝트를 만들고 지우고 옮기는 일은 서버(와 혼자 하는 게임)만 한다. 대상 칸이 없거나 지우는 중이거나 클라이언트의 월드면 false 입니다. */
            static bool tryGetTarget( const ActionContext& context, GameObject*& pOutTarget, GameObjectManager*& pOutManager )
            {
                pOutTarget  = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                pOutManager = pOutTarget != nullptr ? pOutTarget->getMutableManager() : nullptr;
                return pOutManager != nullptr && pOutTarget->isDestroyed() == false; // 되감기가 꺼 둔 것을 다시 바꾸지 않는다
            }

            /** @brief @p object 의 월드 자리입니다. 장면 컴포넌트가 없으면 오류를 남기고 비어 있습니다 — 원점으로 접으면 물체가 월드 원점으로 옮겨지거나 거기 선다. */
            static optional<float3> findPosition( const GameObject& object, const utf8* pAction )
            {
                const optional<float3> position = object.findWorldPosition();
                if ( position.has_value() == false )
                    SW_LOG_ERROR_ID( "ObjectActions.NoPosition", "%#: object '%#' has no scene component, so it has no position", pAction, object.getName().c_str() );
                return position;
            }

            /** @brief 프리팹 @p path 를 @p position 에 세웁니다. 못 세우면 오류를 남기고 nullptr 입니다. */
            static GameObject* spawnAt( GameObjectManager& manager, const string& path, const float3& position )
            {
                GameObject* const pSpawn = PrefabCache::spawnInScene( manager, path, SpawnLifetime::Persistent );
                SceneComponent*   pScene = pSpawn != nullptr ? pSpawn->getPrimarySceneComponent() : nullptr;
                if ( pScene == nullptr )
                {
                    SW_LOG_ERROR_ID( "ObjectActions.SpawnFailed", "object.spawn/replace: prefab '%#' could not be spawned or has no scene component", path.c_str() );
                    if ( pSpawn != nullptr )
                        manager.destroyGameObject( pSpawn ); // 실패로 알리는 동작이 세운 것을 씬에 남기지 않는다(replace 는 원래 것도 그대로 둔다)
                    return nullptr;
                }
                pScene->setWorldPosition( position );
                return pSpawn;
            }

            static ActionResult runDestroy( ActionContext& context, const EmptyParams& /*params*/ )
            {
                GameObject*        pTarget  = nullptr;
                GameObjectManager* pManager = nullptr;
                if ( tryGetTarget( context, pTarget, pManager ) == false )
                    return ActionResult::Failed;
                pManager->destroyGameObject( pTarget );
                return ActionResult::Succeeded;
            }

            static ActionResult runReplace( ActionContext& context, const ObjectPrefabParams& params )
            {
                GameObject*        pTarget  = nullptr;
                GameObjectManager* pManager = nullptr;
                if ( tryGetTarget( context, pTarget, pManager ) == false )
                    return ActionResult::Failed;
                // 바꿀 것이 서지 못하면 원래 것을 지우지 않는다(물체가 조용히 사라지지 않게).
                const optional<float3> position = findPosition( *pTarget, "object.replace" );
                if ( position.has_value() == false )
                    return ActionResult::Failed;
                const GameObject* const pReplacement = spawnAt( *pManager, params._prefab.path(), *position );
                if ( pReplacement == nullptr )
                    return ActionResult::Failed;
                pManager->destroyGameObjectAfterTransfer( pTarget, GameObjectManager::makeReplacementUndo( pReplacement->getHandle() ) );
                return ActionResult::Succeeded;
            }

            static ActionResult runSpawn( ActionContext& context, const ObjectPrefabParams& params )
            {
                GameObject*        pTarget  = nullptr;
                GameObjectManager* pManager = nullptr;
                if ( tryGetTarget( context, pTarget, pManager ) == false )
                    return ActionResult::Failed;
                const optional<float3> position = findPosition( *pTarget, "object.spawn" );
                if ( position.has_value() == false )
                    return ActionResult::Failed;
                return spawnAt( *pManager, params._prefab.path(), *position ) != nullptr ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runTeleport( ActionContext& context, const ObjectTeleportParams& params )
            {
                GameObject*        pTarget  = nullptr;
                GameObjectManager* pManager = nullptr;
                if ( tryGetTarget( context, pTarget, pManager ) == false )
                    return ActionResult::Failed;
                const GameObject* const pDestination = pManager->findGameObjectByName( params._to );
                SceneComponent* const   pScene       = pTarget->getPrimarySceneComponent();
                if ( pDestination == nullptr || pScene == nullptr )
                    return ActionResult::Failed;
                const optional<float3> destination = findPosition( *pDestination, "object.teleport" );
                if ( destination.has_value() == false )
                    return ActionResult::Failed;
                // 경로를 쓸지 않고 옮기며 남은 운동(강체 · 캐릭터)도 버린다 — 빠진 열쇠가 제자리에서 다시 떨어지지 않게. 볼륨(`TeleportTriggerComponent`)과 같은 길이다.
                pScene->teleportTo( *destination, TeleportType::ResetPhysics );
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( ObjectDestroy, "object.destroy", EmptyParams, &ObjectGameActionsInternal::runDestroy );
    SW_GAME_ACTION( ObjectReplace, "object.replace", ObjectPrefabParams, &ObjectGameActionsInternal::runReplace );
    SW_GAME_ACTION( ObjectSpawn, "object.spawn", ObjectPrefabParams, &ObjectGameActionsInternal::runSpawn );
    SW_GAME_ACTION( ObjectTeleport, "object.teleport", ObjectTeleportParams, &ObjectGameActionsInternal::runTeleport );
} // namespace sw

#include "ObjectGameActions.cpp.gen.inl"
