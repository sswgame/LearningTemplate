/**
 * @file CharacterDebugSubsystem.h
 * @brief 캐릭터별 디버그 설정(`*.characterdebug.xml`)과 그것을 몸에 거는 쪽(`ICharacterDebugSubsystem` 구현)입니다. 개발 전용 모듈이라 배포에는 없다.
 * @details XML 형식(dev 팩의 `<Data>` 줄이 선언한다):
 * @code
 *     <CharacterDebugCatalog>
 *       <CharacterDebug id="plains_wolf" invulnerable="true"/>
 *     </CharacterDebugCatalog>
 * @endcode
 *          설정을 더할 때 고치는 곳은 `CharacterDebugDef` 의 칸 하나와 그것을 거는 `applyTo` 이고, 캐릭터를 더할 때는 데이터 한 줄이다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Character/ICharacterDebugSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 캐릭터 하나의 디버그 설정입니다(`<CharacterDebug>`). */
    REFLECT()
    struct CharacterDebugDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<CharacterDef> _id{};
        PROPERTY( Name = "invulnerable", Tooltip = "Individuals of this character never lose health" )
        bool _bInvulnerable{ false };
    };

    /** @class CharacterDebugCatalog @brief `<CharacterDebugCatalog>` 의 목록입니다. */
    class CharacterDebugCatalog : public GameCatalog<CharacterDebugDef, XMLCatalog<CharacterDebugCatalog>>
    {
        friend class XMLCatalog<CharacterDebugCatalog>;

    public:
        SW_PACK_CATALOG_TYPE( characterdebug );

    private:
        static constexpr const utf8* kXMLRootName = "CharacterDebugCatalog"; ///< 루트 원소(`XMLCatalog`)

        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool   loadEntry( const XMLNode& node, ValidationContext& context );
    };

    SW_DECLARE_SHARED_ASSET_CACHE(, CharacterDebugCatalog );

    /**
     * @class CharacterDebugSubsystem
     * @brief 무적 캐릭터 id 를 게임 인스턴스 동안 들고, 몸의 어빌리티 시스템 태그와 `HealthStateMachine` 칸에 겁니다.
     * @details 체력 칸은 리플렉션으로 찾는다(컴포넌트의 `PROPERTY` 인 `HealthStateMachine` 모두) — 체력을 든 컴포넌트를 더할 때 여기 고칠 것이 없다.
     */
    class CharacterDebugSubsystem final : public ICharacterDebugSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "CharacterDebugSubsystem", MemoryTag::Game );

        CharacterDebugSubsystem();

        /** @brief 게임 팩 목록의 `characterdebug` 파일을 모두 읽습니다. 읽지 못하면 `Failed` 입니다. */
        SubsystemInitResult initializeSubsystem() override;

        void applyTo( GameObject& body, const hashed_string& characterID ) override;
        bool isInvulnerable( const hashed_string& characterID ) const override { return ContainerUtil::contains( _uniqueInvulnerableID, characterID ); }
        void setInvulnerable( const hashed_string& characterID, bool bInvulnerable ) override;

        /** @brief @p catalog 의 무적 줄을 더합니다. */
        void addDefaults( const CharacterDebugCatalog& catalog );

        /** @brief 몸 @p body 의 무적을 켜거나 끕니다(어빌리티 시스템의 `State.Invulnerable.Cheat` 태그, 체력 칸의 피해 면역). 받을 것이 하나도 없으면 false 입니다. */
        static bool setBodyImmune( GameObject& body, bool bImmune );
        /** @brief 몸 @p body 에 걸린 무적(태그나 피해 면역)이 하나라도 있으면 true 입니다. */
        [[nodiscard]] static bool isBodyImmune( GameObject& body );

    private:
        unordered_set<hashed_string> _uniqueInvulnerableID;
    };
} // namespace sw
