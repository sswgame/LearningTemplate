#include "pch.h"

#include "Dev/Game/Gameplay/Character/CharacterDebugSubsystem.h"

#include "Core/Log/Logger.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SW_MODULE_SHARED_ASSET_CACHE( CharacterDebugCatalog, CharacterDebugCatalog, , CharacterDebugCatalog::kAssetType.withLoader( AssetTypeLoader::of<CharacterDebugCatalog>( MemoryTag::Game ) ) );

    namespace
    {
        struct CharacterDebugSubsystemInternal
        {
            /** @brief 치트가 다는 태그입니다. 무적 태그의 하위라 무적 판정(`hasMatchingTag`)이 함께 보고, 이펙트가 준 무적과 따로 센다. */
            static TagID getCheatTag()
            {
                static constexpr HashedNameLiteral kCheatName{ "State.Invulnerable.Cheat" };
                return TagRegistry::requireNative( kCheatName );
            }

            /** @brief @p body 의 컴포넌트가 `PROPERTY` 로 든 체력 기계마다 @p visit( HealthStateMachine& ) 를 부릅니다. */
            // shortcut: 컴포넌트 칸만 본다(속 구조체 · 컨테이너 안의 체력은 빠진다), 키트 전투 · 대전 상태에도 무적이 필요해지면 구조체 칸을 따라 내려간다
            template <typename TVisit>
            static void forEachHealth( GameObject& body, TVisit&& visit )
            {
                const TypeRegistry& registry = GameInstanceSubsystem::getSubsystem<TypeRegistry>();
                body.forEachComponent( [&registry, &visit]( Component* pComponent )
                {
                    const TypeInfo* const pType = pComponent->getCachedTypeInfo();
                    if ( pType == nullptr )
                        return;
                    pType->forEachProperty( [&registry, &visit, pComponent]( const PropertyInfo& property )
                    {
                        if ( property._bIsContainer == SW_FALSE && property.resolveValueTypes( registry ).findStructType() == HealthStateMachine::StaticType() )
                            visit( *static_cast<HealthStateMachine*>( property.getRawPointer( static_cast<void*>( pComponent ) ) ) ); // 기반이 객체 맨 앞이다
                    } );
                } );
            }
        };
    } // namespace

    XMLElementReadResult CharacterDebugCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<CharacterDebugCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&CharacterDebugCatalog::loadEntry>( "CharacterDebug" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool CharacterDebugCatalog::loadEntry( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, *this );
    }

    CharacterDebugSubsystem::CharacterDebugSubsystem()
        : _uniqueInvulnerableID{}
    {
    }

    SubsystemInitResult CharacterDebugSubsystem::initializeSubsystem()
    {
        const GameConfig& config = GameInstanceSubsystem::getSubsystem<const GameConfig>();
        if ( config._packRoot.get().empty() )
            return SubsystemInitResult::Succeeded; // 게임 팩이 없는 실행(테스트 게임 인스턴스)은 설정도 없다
        const expected<shared_ptr<const ContentPackList>> packs = ContentPackList::loadCached( config._packRoot.get() );
        if ( packs.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CharacterDebug.PacksUnread", "캐릭터 디버그 설정을 찾을 팩 목록을 읽지 못했습니다: %#", packs.error() );
            return SubsystemInitResult::Failed;
        }
        const expected<vector<string>> listAssetID = ( *packs )->resolveTypeInEveryPack( CharacterDebugCatalog::kDataType );
        if ( listAssetID.has_value() == false )
        {
            SW_LOG_ERROR_ID( "CharacterDebug.FilesUnresolved", "캐릭터 디버그 설정 파일을 찾지 못했습니다: %#", listAssetID.error() );
            return SubsystemInitResult::Failed;
        }
        for ( const string& assetID : *listAssetID )
        {
            // 게임 인스턴스가 다시 설 때마다 읽지 않게 캐시가 쥐어 둔다(`MinigameCatalog::loadCatalogs` 와 같다)
            const SharedAssetRef<CharacterDebugCatalog> pCatalog = SharedAssetCache<CharacterDebugCatalog>::loadRetained( assetID );
            if ( pCatalog == nullptr )
            {
                SW_LOG_ERROR_ID( "CharacterDebug.FileUnread", "캐릭터 디버그 설정 '%#' 을 읽지 못했습니다", assetID.c_str() );
                return SubsystemInitResult::Failed;
            }
            addDefaults( *pCatalog );
        }
        return SubsystemInitResult::Succeeded;
    }

    void CharacterDebugSubsystem::addDefaults( const CharacterDebugCatalog& catalog )
    {
        for ( const CharacterDebugDef& def : catalog.getAll() )
        {
            if ( def._bInvulnerable )
                _uniqueInvulnerableID.insert( def._id.key() );
        }
    }

    void CharacterDebugSubsystem::applyTo( GameObject& body, const hashed_string& characterID )
    {
        if ( isInvulnerable( characterID ) && setBodyImmune( body, true ) == false )
            SW_LOG_WARNING_ID( "CharacterDebug.NothingToProtect", "무적 캐릭터 '%#' 의 몸 '%#' 에 어빌리티 시스템도 체력 칸도 없습니다", characterID.c_str(), body.getName().c_str() );
    }

    void CharacterDebugSubsystem::setInvulnerable( const hashed_string& characterID, bool bInvulnerable )
    {
        if ( bInvulnerable )
            _uniqueInvulnerableID.insert( characterID );
        else
            _uniqueInvulnerableID.erase( characterID );
        const SceneSubsystem* const pScenes  = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        GameObjectManager* const    pManager = pScenes != nullptr ? pScenes->findActiveObjectManager() : nullptr;
        if ( pManager == nullptr )
            return;
        for ( CharacterIdentityComponent* const pIdentity : pManager->getComponentRegistry().getAll<CharacterIdentityComponent>() )
        {
            if ( pIdentity->getIdentity()._characterID.key() == characterID )
                (void)setBodyImmune( pIdentity->getOwner(), bInvulnerable ); // 받을 것이 없는 몸은 시작할 때 알렸다
        }
    }

    bool CharacterDebugSubsystem::setBodyImmune( GameObject& body, bool bImmune )
    {
        bool                          bFound     = false;
        AbilitySystemComponent* const pAbilities = body.getComponent<AbilitySystemComponent>();
        if ( pAbilities != nullptr )
        {
            bFound                    = true;
            const TagID        tag    = CharacterDebugSubsystemInternal::getCheatTag();
            TagCountContainer& tags   = pAbilities->getOwnedTagCounts();
            const bool         bHasIt = tags.getCount( tag ) > 0;
            if ( bImmune != bHasIt )
                tags.updateCount( tag, bImmune ? 1 : -1 );
        }
        CharacterDebugSubsystemInternal::forEachHealth( body, [bImmune, &bFound]( HealthStateMachine& health )
        {
            health.setDamageImmune( bImmune );
            bFound = true;
        } );
        return bFound;
    }

    bool CharacterDebugSubsystem::isBodyImmune( GameObject& body )
    {
        AbilitySystemComponent* const pAbilities = body.getComponent<AbilitySystemComponent>();
        bool                          bImmune    = pAbilities != nullptr && pAbilities->getOwnedTagCounts().getCount( CharacterDebugSubsystemInternal::getCheatTag() ) > 0;
        CharacterDebugSubsystemInternal::forEachHealth( body, [&bImmune]( HealthStateMachine& health )
        { bImmune = bImmune || health.isDamageImmune(); } );
        return bImmune;
    }

    SW_MODULE_SUBSYSTEM( GameInstance, CharacterDebugSubsystem, ICharacterDebugSubsystem );
} // namespace sw
