/**
 * @file CharacterSpawner.h
 * @brief 캐릭터 카탈로그의 항목 하나를 씬에 세웁니다. 데이터는 행동 `character.spawn(catalog=…, character=…)` 으로 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct float3;

    /** @brief 한 개체에 굴린 크기 · 장비입니다. */
    struct SW_GAME_API CharacterRoll
    {
        /**
         * @brief @p def 의 개체 하나를 @p seed 로 굴립니다. 같은 정의와 씨앗이면 늘 같은 결과입니다.
         * @details 크기와 장비 칸마다 수열이 따로라, 장비 줄을 더하거나 빼도 다른 칸과 크기가 바뀌지 않는다.
         * @param seed 0 이 아니어야 합니다.
         * @return 전리품 표가 칸 하나에 아이템을 여럿 냈으면 오류를 남기고 비어 있습니다.
         */
        [[nodiscard]] static optional<CharacterRoll> tryMake( const CharacterCatalog& catalog, const CharacterDef& def, uint32 seed );

        CharacterIdentity             _identity{};
        vector<CharacterEquipmentDef> _listEquipment{}; ///< `_item` 만 채운다. 없음이 나온 칸은 빠진다
    };

    /** @brief 캐릭터 하나를 세우는 길입니다. */
    struct SW_GAME_API CharacterSpawner
    {
        /**
         * @brief @p characterID 의 캐릭터를 월드 자리 @p position 에 세웁니다. 게임 스레드, 틱 밖. 상태를 정하는 월드(혼자 하는 판 · 서버)만 부릅니다.
         * @param seed 이 개체의 씨앗입니다. 서버가 숨겨야 하면 부르는 쪽이 `WorldSeed` 에서 얻습니다.
         * @return 정의가 없거나 몸을 세우지 못하면 오류를 남기고 nullptr 입니다. 세우다 만 것은 씬에 남지 않습니다.
         */
        [[nodiscard]] static GameObject* spawn( GameObjectManager& manager, const CharacterCatalog& catalog, const CatalogKey<CharacterDef>& characterID, const float3& position, uint32 seed );
    };
} // namespace sw
