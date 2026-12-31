/**
 * @file PreloadRefTestComponent.h
 * @brief 프리팹을 가리키는 칸 하나를 가진 컴포넌트입니다. 미리 읽기 테스트들이 씁니다. 개발 구성만 코드젠하고 "Add Component" 메뉴에 나오지 않습니다.
 */
#pragma once
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 씬의 미리 읽기 모음(`Scene::collectPreloadAssetPaths`)이 컴포넌트 칸을 보는지, 시작이 그 읽기를 기다리는지 본다. */
    REFLECT( HideInMenu )
    struct SW_API PreloadRefTestComponent : public Component
    {
        REFLECT_BODY();
        /** @brief 아무것도 가리키지 않는 프리팹입니다. */
        static constexpr const utf8* kPlainPrefabXML = "<Prefab formatVersion=\"0\" name=\"Part\"><GameObject _schemaVersion=\"0\" _name=\"Part\" _bActive=\"true\"><_listComponent>"
                                                       "<SceneComponent _localID=\"1\" /></_listComponent></GameObject></Prefab>";

        PROPERTY()
        AssetRef<PrefabAsset> _prefab;

        explicit PreloadRefTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief @p manager 에 프리팹 @p prefabID 를 가리키는 오브젝트 하나를 더하고 목록에 바로 올립니다. */
        [[nodiscard]] static bool addObject( GameObjectManager& manager, string_view prefabID )
        {
            GameObject* const              pObject    = manager.createGameObject( hashed_string( "PreloadRef" ) );
            PreloadRefTestComponent* const pComponent = pObject != nullptr ? pObject->addComponent<PreloadRefTestComponent>() : nullptr;
            if ( pComponent == nullptr || pComponent->_prefab.assign( prefabID ) == false )
                return false;
            manager.mergePendingAdds();
            return true;
        }
    };
} // namespace sw
