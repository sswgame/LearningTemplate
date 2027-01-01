#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `character.spawn` 의 칸입니다. */
    REFLECT()
    struct CharacterSpawnParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Character catalog (*.characters.xml)" )
        AssetRef<CharacterCatalog> _catalog{};
        PROPERTY( Required, Tooltip = "Character id in the CharacterCatalog, spawned at the target's position" )
        hashed_string _character{};
        PROPERTY( Min = 1, Tooltip = "Seed of the individual rolls when the world has no server seed" )
        uint32 _seed{ 1 };
    };

    namespace
    {
        /** @brief 대상 자리에 캐릭터를 세웁니다. 대상 · 카탈로그 · 항목이 없으면 실패입니다. */
        ActionResult runCharacterSpawn( ActionContext& context, const CharacterSpawnParams& params )
        {
            GameObject* const        pTarget  = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
            GameObjectManager* const pManager = pTarget != nullptr ? pTarget->getMutableManager() : nullptr;
            SceneComponent* const    pScene   = pManager != nullptr && pTarget->isDestroyed() == false ? pTarget->getPrimarySceneComponent() : nullptr;
            const auto               pCatalog = params._catalog.load();
            if ( pScene == nullptr || pCatalog == nullptr )
                return ActionResult::Failed;
            // 씨앗이 정해진 월드에서도 잇달아 세운 개체가 서로 다르게, 지금 있는 캐릭터 수를 섞는다.
            const uint32 characterCount = static_cast<uint32>( pManager->getComponentRegistry().getAll<CharacterIdentityComponent>().size() );
            const uint32 seed           = DeterministicRandom32::deriveSeed( WorldSeed::makeForWorld( *pScene, params._seed ).getValue(), characterCount );
            return CharacterSpawner::spawn( *pManager, *pCatalog, CatalogKey<CharacterDef>{ params._character }, pScene->getWorldPosition(), seed ) != nullptr ? ActionResult::Succeeded : ActionResult::Failed;
        }
    } // namespace

    SW_GAME_ACTION( CharacterSpawn, "character.spawn", CharacterSpawnParams, &runCharacterSpawn );
} // namespace sw

#include "CharacterGameActions.cpp.gen.inl"
