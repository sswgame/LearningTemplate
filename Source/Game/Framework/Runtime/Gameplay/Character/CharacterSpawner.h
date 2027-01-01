/**
 * @file CharacterSpawner.h
 * @brief 캐릭터 카탈로그의 항목 하나를 씬에 세웁니다. 데이터는 행동 `character.spawn(catalog=…, character=…)` 으로 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Prefab/SpawnLifetime.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct float3;

    /**
     * @brief 개체 하나를 다시 세울 값입니다: 누구인지, 굴린 크기와 씨앗, 입은 장비. 몸을 걷는 쪽(보관함 · 편성)이 들고 있다가 같은 개체를 다시 세웁니다.
     * @details 몸이 바뀌어도(진화) 정체의 캐릭터 id 만 바꾸면 크기 · 외형 씨앗 · 장비가 따라간다.
     */
    REFLECT()
    struct SW_GAME_API CharacterRecord
    {
        REFLECT_BODY();

        PROPERTY()
        CharacterIdentity _identity{};
        PROPERTY()
        vector<CharacterEquipmentDef> _listEquipment{}; ///< 굴린 장비. 몸을 걷을 때(`capture`)까지 남고, 장비 상태를 되살린 몸은 입지 않는다. `_item` 만 채운다. 없음이 나온 칸은 빠진다
        PROPERTY()
        vector<uint8> _equipmentState{}; ///< 몸에서 받은 장비 칸과 가방(`CharacterEquipmentComponent` 상태 바이트)

        /**
         * @brief @p catalog 의 캐릭터 @p characterID 의 개체 하나를 @p seed 로 굴립니다. 같은 정의와 씨앗이면 늘 같은 결과입니다.
         * @details 크기와 장비 칸마다 수열이 따로라, 장비 줄을 더하거나 빼도 다른 칸과 크기가 바뀌지 않는다.
         * @param seed 0 이 아니어야 합니다. 서버가 숨겨야 하면 부르는 쪽이 `WorldSeed` 에서 얻습니다.
         * @return 그 캐릭터가 없거나 전리품 표가 칸 하나에 아이템을 여럿 냈으면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] static optional<CharacterRecord> tryRoll( const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID, uint32 seed );
        /** @brief 손에 든 카탈로그(편집 중인 것)의 @p def 를 같은 규칙으로 굴립니다. 정체의 `_catalog` 는 비어 있어 몸을 세우지는 못합니다. */
        [[nodiscard]] static optional<CharacterRecord> tryRoll( const CharacterCatalog& catalog, const CharacterDef& def, uint32 seed );
        /** @brief 몸 @p body 의 지금 정체와 장비를 담습니다. 시작하기 전의 몸이면 아직 입지 않은 장비도 담습니다. */
        void capture( const GameObject& body );
        /**
         * @brief 이 기록을 방금 세운 @p body 에 입힙니다(능력 세트 · 외형 · 태그 · 크기 · 장비). 시작 전에 한 번 부릅니다.
         * @return 카탈로그에 그 캐릭터가 없거나 몸이 이미 시작했으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool applyTo( GameObject& body ) const;
        /**
         * @brief 이 기록의 개체를 월드 자리 @p position 에 이름 @p pName 으로 세웁니다. 게임 스레드, 틱 밖.
         * @return 정의가 없거나 몸을 세우지 못하면 오류를 남기고 nullptr 입니다. 세우다 만 것은 씬에 남지 않습니다.
         */
        [[nodiscard]] GameObject* spawn( GameObjectManager& manager, const float3& position, SpawnLifetime lifetime, const utf8* pName ) const;
    };

    /** @brief 캐릭터 하나를 세우는 길입니다. */
    struct SW_GAME_API CharacterSpawner
    {
        /** @brief @p characterID 의 개체를 @p seed 로 굴려(`CharacterRecord::tryRoll`) 씬에 남는 몸으로 세웁니다. 상태를 정하는 월드(혼자 하는 판 · 서버)만 부릅니다. */
        [[nodiscard]] static GameObject* spawn( GameObjectManager& manager, const AssetRef<CharacterCatalog>& catalog, const CatalogKey<CharacterDef>& characterID, const float3& position, uint32 seed );
    };
} // namespace sw
