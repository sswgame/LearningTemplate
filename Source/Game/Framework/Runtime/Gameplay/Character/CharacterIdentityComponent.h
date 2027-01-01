/**
 * @file CharacterIdentityComponent.h
 * @brief 스폰한 캐릭터가 카탈로그의 누구이고, 이 개체에 굴린 크기 · 장비가 무엇인지 듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/Movement/IBodyScaleSource.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 개체 하나의 정체입니다. 굴린 결과를 그대로 들어, 카탈로그의 범위 · 무게가 바뀌어도 이미 만난 개체는 바뀌지 않습니다.
     * @details 이름 칸은 복제 스키마에 실을 수 없어, 남에게 보낼 값은 `CharacterLookState` 가 따로 모은다.
     */
    REFLECT()
    struct SW_GAME_API CharacterIdentity
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Character catalog (*.characters.xml)" )
        AssetRef<CharacterCatalog> _catalog{};
        PROPERTY( Tooltip = "Character id in the catalog" )
        CatalogKey<CharacterDef> _characterID{};
        PROPERTY( Tooltip = "Seed this individual was rolled with; 0 = placed by hand, nothing was rolled" )
        uint32 _seed{ 0 };
        PROPERTY( Min = 0.1, Max = 10.0, Tooltip = "Scale already applied to the body root on top of the prefab size" )
        float32 _scale{ 1.0f }; ///< 프리팹 크기에 곱한 배율(범위는 `CharacterScaleRange` 와 같다)
    };

    /**
     * @class CharacterIdentityComponent
     * @brief `CharacterSpawner` 가 스폰한 몸에 붙입니다(씬에 손으로 놓은 몸은 `_catalog` · `_characterID` 를 적어 붙인다). 배율은 루트의 로컬 배율에도 곱해져 있어 캡슐 · 루트 모션 · 군중이 따르고, 걷기 애니메이션과 카메라에는 `IBodyScaleSource` 로 알립니다.
     * @details 장비는 `CharacterEquipmentComponent` 가 시작해야 입을 수 있다. 굴린 장비를 들고 있다가 시작에서 한 번 넘기고 비운다 — 그 뒤의 정본은 장비 컴포넌트의 상태다.
     *          장비 컴포넌트가 되살린 상태로 시작했으면 굴린 장비는 입히지 않는다. 그래서 기록(`CharacterRecord`)은 몸에 넘긴 뒤에도 굴린 장비를 지우지 않고, 언제 저장해도 잃거나 겹치지 않는다.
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
        /** @brief 이 몸의 카탈로그 항목입니다. 역할 규칙(`CharacterDef::_tame`)은 여기서 읽습니다. 카탈로그에 없거나, 손으로 놓은 몸이 시작하기 전이면 nullptr 입니다. */
        const CharacterDef* findDefinition() const { return _pCatalog != nullptr ? _pCatalog->find( _identity._characterID ) : nullptr; }
        /** @brief 아직 장비 컴포넌트에 넘기지 않은 굴린 장비입니다. 시작한 뒤에는 비어 있습니다. */
        const vector<CharacterEquipmentDef>& getPendingEquipment() const { return _listPendingEquipment; }
        /** @brief `IBodyScaleSource` 포트의 몸통입니다. */
        float32 getBodyScale() const { return _identity._scale; }

    private:
        PROPERTY( Category = "Character", DisplayName = "Identity", Tooltip = "Catalog entry this body is and what was rolled for it; the spawner fills it, a body placed by hand names its character here" )
        CharacterIdentity _identity{};
        PROPERTY( RuntimeState )
        vector<CharacterEquipmentDef>    _listPendingEquipment{};
        SharedAssetRef<CharacterCatalog> _pCatalog{}; ///< `_identity._catalog` 를 `initialize` · `onBeginPlay` 에서 받는다

        PROPERTY( Interface = IBodyScaleSource )
        BodyScaleSourcePort<CharacterIdentityComponent> _bodyScalePort{ *this };
    };
} // namespace sw
