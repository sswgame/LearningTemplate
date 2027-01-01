#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SW_MODULE_SHARED_ASSET_CACHE( Character, CharacterCatalog, SW_GAME_API, CharacterCatalog::kAssetType.withLoader( AssetTypeLoader::of<CharacterCatalog>( MemoryTag::Game ) ) );

    float32 CharacterTameDef::computeChance( int32 affinity ) const
    {
        return MathUtil::clamp( _baseChance + _chancePerAffinity * static_cast<float32>( affinity ), 0.0f, 1.0f );
    }

    optional<TamingResult> CharacterTameDef::findRejection( float32 healthRatio, float32 distance, bool bHasTool, bool bHasFood ) const
    {
        if ( healthRatio <= 0.0f )
            return TamingResult::Dead;
        if ( distance > _reach )
            return TamingResult::TooFar;
        if ( healthRatio > _maxHealthRatio )
            return TamingResult::TooHealthy;
        if ( _tool.empty() == false && bHasTool == false )
            return TamingResult::NoTool;
        if ( bHasFood == false )
            return TamingResult::NoFood;
        return nullopt;
    }

    const EvolutionDef* CharacterTameDef::findEvolution( int32 level, int32 loyalty ) const
    {
        EvolutionContext context;
        context._level      = level;
        context._friendship = loyalty;
        for ( const EvolutionDef& evolution : _listEvolution )
        {
            if ( evolution.isMet( context ) && evolution.hasMaterials( nullptr, false ) )
                return &evolution;
        }
        return nullptr;
    }

    void CharacterCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        for ( const CharacterDef& def : getAll() )
        {
            inoutListPath.push_back( def._body.path() );
            if ( def._tame.has_value() )
                inoutListPath.push_back( def._tame->_controllerPrefab.path() );
            if ( def._recruit.has_value() && def._recruit->_aiPrefab.empty() == false )
                inoutListPath.push_back( def._recruit->_aiPrefab.path() );
        }
    }

    bool CharacterCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootDefRead] = root.readProperties<CharacterCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootDefRead == false )
            return false;
        if ( rootDef._loot.empty() == false )
        {
            _pLoot = rootDef._loot.load();
            if ( _pLoot == nullptr )
            {
                context.addError( "CharacterCatalog.LootNotLoaded", "장비를 굴릴 전리품 카탈로그 '%#' 를 읽지 못했다", rootDef._loot.path().c_str() );
                return false;
            }
        }
        using Element                          = XMLCatalogElement<CharacterCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CharacterCatalog::loadCharacter>( kCharacterElement ),
        };
        if ( XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean() == false )
            return false;
        bool bValid = true;
        for ( const CharacterDef& def : getAll() )
        {
            if ( def._tame.has_value() == false )
                continue;
            for ( const EvolutionDef& evolution : def._tame->_listEvolution )
            {
                const CharacterDef* const pTarget = find( evolution._targetID );
                if ( pTarget == nullptr || pTarget->_tame.has_value() )
                    continue;
                context.addError( "CharacterCatalog.EvolutionTargetNotTameable", "캐릭터 '%#' 의 <Evolve to='%#'> 대상에 <Tame> 이 없다 - 진화한 뒤 먹이 · 명령을 받지 못한다", def._id.c_str(), evolution._targetID.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    bool CharacterCatalog::loadCharacter( const XMLNode& node, ValidationContext& context )
    {
        const PropertyReadResult<CharacterDef> read   = XMLFields::readProperties<CharacterDef>( node, context );
        bool                                   bValid = read._bValid;
        if ( bValid )
        {
            const bool bEquipmentValid = validateEquipment( read._value, context );
            const bool bTameValid      = validateTame( read._value, context );
            const bool bBodyValid      = validateBody( read._value, context );
            bValid                     = bEquipmentValid && bTameValid && bBodyValid;
        }
        return GameDataXML::validateAdded( tryAdd( read._value ), context ) && bValid;
    }

    bool CharacterCatalog::validateTame( const CharacterDef& def, ValidationContext& context )
    {
        if ( def._tame.has_value() == false )
            return true;
        // 길든 생물에는 시간대 · 장소 · 교환을 주는 곳이 없다.
        constexpr EvolutionCondition kSupported = EvolutionCondition::Item | EvolutionCondition::Level | EvolutionCondition::Friendship | EvolutionCondition::Material;
        bool                         bValid     = true;
        for ( const EvolutionDef& evolution : def._tame->_listEvolution )
        {
            const utf8* const pUnsupported = evolution.findUnsupportedCondition( kSupported );
            if ( pUnsupported == nullptr )
                continue;
            context.addError( "CharacterCatalog.EvolutionConditionUnsupported", "캐릭터 '%#' 의 <Evolve to='%#'> 는 '%#' 를 쓸 수 없다 - 길든 생물에는 그 조건이 없다", def._id.c_str(), evolution._targetID.c_str(),
                              pUnsupported );
            bValid = false;
        }
        return bValid;
    }

    bool CharacterCatalog::validateEquipment( const CharacterDef& def, ValidationContext& context ) const
    {
        bool bValid = true;
        for ( size_t index = 0; index < def._listEquipment.size(); ++index )
        {
            const CharacterEquipmentDef& equipment = def._listEquipment[index];
            if ( equipment._item.empty() == equipment._loot.empty() )
            {
                context.addError( "CharacterCatalog.EquipmentSource", "캐릭터 '%#' 의 장비 칸 '%#' 은 item 과 loot 중 정확히 하나를 적는다", def._id.c_str(), equipment._slot.c_str() );
                bValid = false;
            }
            const bool bUnknownTable = equipment._loot.empty() == false && ( _pLoot == nullptr || _pLoot->find( equipment._loot ) == nullptr );
            if ( bUnknownTable )
            {
                context.addError( "CharacterCatalog.UnknownLootTable", "캐릭터 '%#' 의 장비 칸 '%#' 이 굴릴 표 '%#' 가 루트의 loot 카탈로그에 없다", def._id.c_str(), equipment._slot.c_str(),
                                  equipment._loot.c_str() );
                bValid = false;
            }
            for ( size_t other = 0; other < index; ++other )
            {
                if ( def._listEquipment[other]._slot != equipment._slot )
                    continue;
                context.addError( "CharacterCatalog.DuplicateSlot", "캐릭터 '%#' 가 장비 칸 '%#' 을 두 번 적었다", def._id.c_str(), equipment._slot.c_str() );
                bValid = false;
            }
        }
        return bValid;
    }

    bool CharacterCatalog::validateBody( const CharacterDef& def, ValidationContext& context )
    {
        if ( def._scale._min > def._scale._max )
        {
            context.addError( "CharacterCatalog.ScaleRange", "캐릭터 '%#' 의 크기 범위가 뒤집혔다(min %# > max %#)", def._id.c_str(), def._scale._min, def._scale._max );
            return false;
        }
        // 카탈로그는 워커가 읽을 수 있다 — 씬 밖 매니저라 컴포넌트 훅을 부르지 않는다(`PrefabAsset::tryMakeBaseState` 와 같다).
        GameObjectManager                   scratch( GameObjectManager::TransientTag{} );
        GameObject* const                   pBody   = scratch.createGameObject( def._id );
        const shared_ptr<const PrefabAsset> pPrefab = def._body.load();
        const bool                          bBuilt  = pPrefab != nullptr && pPrefab->applyStateTo( pBody );
        if ( bBuilt == false || pBody->getPrimarySceneComponent() == nullptr )
        {
            context.addError( "CharacterCatalog.BodyNotBuilt", "캐릭터 '%#' 의 몸 프리팹 '%#' 을 짓지 못했거나 씬 컴포넌트가 없다", def._id.c_str(), def._body.path().c_str() );
            return false;
        }

        struct BodyNeed
        {
            const utf8* _pField;
            bool        _bMissing;
        };
        const BodyNeed arrNeed[] = {
            {"abilitySet",         def._abilitySet.empty() == false && pBody->getComponent<AbilitySystemComponent>() == nullptr},
            {"appearance",   def._appearance.empty() == false && pBody->getComponent<CharacterAppearanceComponent>() == nullptr},
            { "Equipment", def._listEquipment.empty() == false && pBody->getComponent<CharacterEquipmentComponent>() == nullptr},
            {      "Tame",                         def._tame.has_value() && pBody->getComponent<TameableComponent>() == nullptr},
        };
        bool bValid = true;
        for ( const BodyNeed& need : arrNeed )
        {
            if ( need._bMissing == false )
                continue;
            context.addError( "CharacterCatalog.BodyMissingComponent", "캐릭터 '%#' 는 '%#' 을 적었지만 몸 프리팹에 그것을 받을 컴포넌트가 없다", def._id.c_str(), need._pField );
            bValid = false;
        }

        const NavMeshAgentComponent* const pAgent = pBody->getComponent<NavMeshAgentComponent>();
        if ( pAgent == nullptr )
            return bValid;
        const NavMeshSettings&       settings = NavMeshSettings::getLoaded( GameInstanceSubsystem::getSubsystem<EngineDefaultAssetsSubsystem>() );
        const NavAgentTypeDef* const pType    = settings.findAgentType( pAgent->getAgentType() );
        if ( pType == nullptr )
        {
            context.addError( "CharacterCatalog.UnknownAgentType", "캐릭터 '%#' 의 몸이 모르는 내비 에이전트 종류 '%#' 를 쓴다", def._id.c_str(), pAgent->getAgentType().c_str() );
            return false;
        }
        // 구운 내비메시는 종류의 반지름만큼만 벽에서 물러나 있다. 그보다 큰 몸은 벽을 뚫고 걷는다.
        const float32 largestRadius = pAgent->makeCrowdParams( *pType )._radius * def._scale._max;
        if ( largestRadius > pType->_radius )
        {
            context.addError( "CharacterCatalog.TooLargeForNavMesh", "캐릭터 '%#' 의 가장 큰 개체 반지름 %# m 가 내비 에이전트 종류 '%#' 의 %# m 를 넘는다 - 크기 범위를 줄이거나 몸의 _agentType 을 바꾼다", def._id.c_str(),
                              largestRadius, pType->_name.c_str(), pType->_radius );
            bValid = false;
        }
        return bValid;
    }
} // namespace sw
