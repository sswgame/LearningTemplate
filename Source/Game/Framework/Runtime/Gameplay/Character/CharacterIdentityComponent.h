/**
 * @file CharacterIdentityComponent.h
 * @brief 스폰한 캐릭터가 카탈로그의 누구이고, 이 개체에 굴린 크기 · 장비가 무엇인지 듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/IBodyScaleSource.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 개체 하나의 정체입니다. 굴린 결과를 그대로 들어, 카탈로그의 범위 · 무게가 바뀌어도 이미 만난 개체는 바뀌지 않습니다.
     * @details 복제로 가는 칸은 크기뿐이다. 캐릭터 id 는 이름이라 복제 스키마에 실을 수 없고, 씨앗은 서버가 숨긴다(`WorldSeed`).
     */
    REFLECT()
    struct SW_GAME_API CharacterIdentity
    {
        REFLECT_BODY();

        PROPERTY()
        CatalogKey<CharacterDef> _characterID{};
        PROPERTY()
        uint32 _seed{ 0 }; ///< 이 개체를 굴린 씨앗
        PROPERTY( Replicated, Min = 0.1, Max = 10.0 )
        float32 _scale{ 1.0f }; ///< 프리팹 크기에 곱한 배율(범위는 `CharacterScaleRange` 와 같다)
    };

    /**
     * @class CharacterIdentityComponent
     * @brief `CharacterSpawner` 가 스폰한 몸에 붙입니다. 배율은 루트의 로컬 배율에도 곱해져 있어 캡슐 · 루트 모션 · 군중이 따르고, 걷기 애니메이션과 카메라에는 `IBodyScaleSource` 로 알립니다.
     * @details 장비는 `CharacterEquipmentComponent` 가 시작해야 입을 수 있다. 굴린 장비를 들고 있다가 시작에서 한 번 넘기고 비운다 — 그 뒤의 정본은 장비 컴포넌트의 상태다.
     *          `onBeginPlay` 는 붙은 차례로 불리므로 스포너가 이 컴포넌트를 마지막에 붙인다.
     */
    REFLECT( Category = "Character", DisplayName = "Character Identity", Tooltip = "Who this spawned body is in the character catalog, and what was rolled for this individual" )
    class SW_GAME_API CharacterIdentityComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( CharacterIdentityComponent );

        explicit CharacterIdentityComponent( GameObject& owner );
        ~CharacterIdentityComponent() override = default;

        void onBeginPlay() override;

        /** @brief 굴린 정체와 장비(`_item` 만 채운 줄)를 받고, 루트에 크기를 곱합니다. 스폰 직후, 시작 전에 한 번 부릅니다. */
        void initialize( const CharacterIdentity& identity, vector<CharacterEquipmentDef>&& listEquipment );

        const CharacterIdentity& getIdentity() const { return _identity; }
        /** @brief 아직 장비 컴포넌트에 넘기지 않은 굴린 장비입니다. 시작한 뒤에는 비어 있습니다. */
        const vector<CharacterEquipmentDef>& getPendingEquipment() const { return _listPendingEquipment; }
        /** @brief `IBodyScaleSource` 포트의 몸통입니다. */
        float32 getBodyScale() const { return _identity._scale; }

    private:
        PROPERTY( RuntimeState )
        CharacterIdentity _identity{};
        PROPERTY( RuntimeState )
        vector<CharacterEquipmentDef> _listPendingEquipment{};

        PROPERTY( Interface = IBodyScaleSource )
        BodyScaleSourcePort<CharacterIdentityComponent> _bodyScalePort{ *this };
    };
} // namespace sw
