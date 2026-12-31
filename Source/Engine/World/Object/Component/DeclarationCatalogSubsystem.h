/**
 * @file DeclarationCatalogSubsystem.h
 * @brief 기동 순서의 선언 표 자리입니다 — 마운트된 팩마다 팩 매니페스트(`ContentPackManifest`)가 `tags` · `flags` 로 적은 표를 읽어 등록 표에 올립니다.
 * @details 읽는 팩은 엔진 · 에디터 · 공용(`common`) · 활성 게임이 싣는 팩 목록(`ContentPackList`, 게임 팩이 먼저) 차례다. 엔진 태그 표만 반드시 있고, 나머지 팩은 표가 없으면 건너뛴다.
 *          한 팩은 표를 여럿 적을 수 있다 — 게임 팩은 미니게임마다 `owner` 를 단 줄 하나다. 소유자와 상관없이 모두 올린다.
 *          팩마다 제 콘텐츠와 그 층 코드가 쓰는 이름만 적는다(언리얼 플러그인 `Config/Tags/<이름>.ini` 와 같다). 같은 이름을 두 팩이 다른 철자로 선언하면 기동이 멈춘다.
 *          태그 · 플래그를 담은 데이터(씬 · 카탈로그 · 조건식)는 모두 기동 뒤에 읽으므로 이 단계가 먼저다. 팩 마운트(`AssetManager`)에 기대므로 그 뒤에 선다.
 *          세션 중에 붙는 팩(모드, `mods/<id>` — 그 팩의 매니페스트 `mods/<id>/<id>.pack.xml`)은 올리는 쪽이 `declarePack` 으로 같은 표를 올리고 내릴 때 `removeNames` 로 그 팩이 더한 이름을 뺀다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 팩 매니페스트가 적는 선언 표의 목록이다(이름 · 데이터 종류 이름 = 파일 접미사 · 엔진 팩에 없으면 기동과 쿠킹이 멈추는지).
// 표를 더하면 여기 한 줄과 그 표의 코드다 — 카탈로그 `<이름>Catalog`, 더한 이름을 담는 `DeclaredNameSet::_list<이름>` 와 그것을 빼는 `removeNames`.
#define SW_DECLARATION_TABLE_LIST( X ) \
    X( Tag, "tags", true )             \
    X( Flag, "flags", false )

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief `<Flag name lifetime scope codeUse>` 입니다. */
    REFLECT()
    struct SW_API FlagCatalogEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        FlagLifetime _lifetime{ FlagLifetime::Permanent }; ///< 적지 않으면 지우지 않는 플래그다
        PROPERTY()
        FlagScope _scope{ FlagScope::World }; ///< 적지 않으면 판에 하나인 플래그다
        PROPERTY()
        hashed_string _codeUse{}; ///< 코드가 이름 글자로 세우거나 읽는 플래그만 적는다(`Read` · `Set` · `ReadSet`). 런타임은 쓰지 않고 짝 검사(`lint feature-refs`)가 읽는다
    };

    /**
     * @class FlagCatalog
     * @brief 읽은 플래그 선언 목록입니다. 읽기는 검사만 하고 올리는 일은 `declareAll` 이 한다(스키마 테스트 · 카탈로그 편집기의 검사 읽기가 표를 바꾸지 않게).
     * @details 팩 하나의 플래그 선언 파일(`*.flags.xml`)은 `<Flags><Flag name="hasKey"/><Flag name="roomAlarm" lifetime="Room"/><Flag name="metGuide" scope="Player"/></Flags>` 꼴이다.
     */
    class SW_API FlagCatalog
    {
    public:
        FlagCatalog();

        /** @brief 에셋 경로의 XML 을 읽습니다. 모르는 요소 · 속성, 이름 없는 줄, 같은 이름 둘은 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 본문을 읽습니다(테스트). 규칙은 `loadFromAsset` 과 같습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 읽은 플래그를 모두 `FlagRegistry` 에 선언합니다. 실패하면 오류(`FlagCatalog.DeclareFailed`)를 남기고 false 입니다.
         * @param pOutListAdded 있으면 이 표가 새로 더한 플래그(다른 표가 이미 선언한 것은 빼고)를 뒤에 붙인다(`TagCatalog::declareAll` 과 같다).
         */
        [[nodiscard]] bool declareAll( string_view sourceName, vector<FlagName>* pOutListAdded = nullptr ) const;

        size_t getCount() const { return _listEntry.size(); }

    private:
        /** @brief 찾은 루트의 줄을 빈 표에 읽습니다(`DataDocumentUtil::loadAssetDocument` 의 읽기). 오류가 하나라도 있으면 표를 비우고 false 입니다(`TagCatalog::readRoot` 와 같다). */
        [[nodiscard]] bool readRoot( const XMLNode& root, ValidationContext& context );

    private:
        vector<FlagCatalogEntryParams> _listEntry;
    };

    /**
     * @class TagCatalog
     * @brief 읽은 태그 선언 목록입니다. 읽기는 검사만 하고, 등록 표에 올리는 일은 `declareAll` 이 한다(스키마 테스트 · 카탈로그 편집기의 검사 읽기가 표를 바꾸지 않게).
     * @details 팩 하나의 태그 선언 파일(`*.tags.xml`)은 계층을 `<Tag>` 를 겹쳐 적는다 — `<Tag name="Ammo"><Tag name="Rifle"/></Tag>` 가 `Ammo` 와 그 자식 `Ammo.Rifle` 을 선언한다.
     *          이름 칸에는 점을 쓰지 않는다. 부모는 표의 나무가 정하고 이름 글자를 잘라 찾지 않는다. 표에 없는 태그를 담은 데이터는 로드 오류다.
     */
    class SW_API TagCatalog
    {
    public:
        TagCatalog();

        /** @brief 에셋 경로의 XML 을 읽습니다. 모르는 요소 · 속성, 이름이 없거나 점을 담은 태그, 같은 부모 아래 같은 이름 둘은 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 본문을 읽습니다(테스트). 규칙은 `loadFromAsset` 과 같습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 읽은 태그를 모두 등록 표에 선언합니다. 해시가 부딪히면 오류(`TagCatalog.DeclareFailed`)를 남기고 false 입니다(앞에서 선언한 것은 남는다).
         * @param pOutListAdded 있으면 이 표가 새로 더한 태그(다른 표가 이미 선언한 것은 빼고)를 선언한 차례로 뒤에 붙인다. 세션 중에 붙는 팩이 내릴 때 뺄 목록이다.
         */
        [[nodiscard]] bool declareAll( string_view sourceName, vector<TagID>* pOutListAdded = nullptr ) const;

        size_t getCount() const { return _listRow.size(); }

    private:
        static constexpr uint32 kNoParent = 0xFFFFFFFFu;

        /** @brief 선언 한 줄입니다. 부모 줄이 늘 앞에 있다. */
        struct Row
        {
            uint32 _parentIndex{ kNoParent };
            string _name{};
        };

        /** @brief 찾은 루트의 `<Tag>` 를 빈 표에 읽습니다(`DataDocumentUtil::loadAssetDocument` 의 읽기). 오류가 하나라도 있으면 표를 비우고 false 입니다. */
        [[nodiscard]] bool readRoot( const XMLNode& root, ValidationContext& context );
        /** @brief @p node 의 `<Tag>` 자식을 @p parentIndex 아래로 읽습니다(끝까지 읽고 오류는 @p context 에 남긴다). */
        void readChildren( const XMLNode& node, uint32 parentIndex, ValidationContext& context );

    private:
        vector<Row> _listRow;
    };

    /** @brief 팩들이 선언 표로 새로 더한 이름입니다(이미 다른 팩이 선언한 이름은 들지 않는다). 더한 차례대로다(태그는 부모가 자식보다 앞). */
    struct DeclaredNameSet
    {
        vector<TagID>    _listTag; ///< 이름은 `SW_DECLARATION_TABLE_LIST` 의 `_list<이름>` 꼴이다(읽는 매크로가 붙여 만든다)
        vector<FlagName> _listFlag;
    };

    /**
     * @class DeclarationCatalogSubsystem
     * @brief 팩들의 태그 · 플래그 선언 표를 읽어 올리는 서브시스템입니다. 표가 틀리면 기동을 멈춘다(대신 쓸 표가 없다).
     */
    class SW_API DeclarationCatalogSubsystem : public Subsystem
    {
    public:
        /** @brief 팩 매니페스트가 적는 선언 표 하나입니다. */
        struct File
        {
            const utf8* _pType;                 ///< 데이터 종류 이름(파일 접미사 `.tags.xml`)
            bool        _bRequiredInEnginePack; ///< 엔진 팩에 없으면 기동 · 쿠킹이 멈춘다
        };

        SW_SUBSYSTEM_NAME( "DeclarationTable", MemoryTag::Reflection );
        SW_SUBSYSTEM_SLOT( DeclarationCatalogSubsystem, Optional, ScopeOnly );

        /** @brief 표마다의 종류(`kTagTableFile` — `TagCatalog`, `kFlagTableFile` — `FlagCatalog`)입니다. 종류 이름은 그 에셋 종류 등록(`SW_ASSET_TYPE`)도 이 값을 쓴다. */
#define SW_DECLARATION_TABLE_FILE( id, type, bRequiredInEnginePack ) static constexpr File k##id##TableFile{ type, bRequiredInEnginePack };
        SW_DECLARATION_TABLE_LIST( SW_DECLARATION_TABLE_FILE )
#undef SW_DECLARATION_TABLE_FILE
        /** @brief 팩마다 읽는 선언 표의 종류입니다. 아무 참조도 표를 가리키지 않으므로 팩 쿠커도 이 목록으로 굽는 팩마다 매니페스트의 그 줄을 담는다. */
        static constexpr File kArrTableFile[] = {
#define SW_DECLARATION_TABLE_ROW( id, type, bRequiredInEnginePack ) k##id##TableFile,
            SW_DECLARATION_TABLE_LIST( SW_DECLARATION_TABLE_ROW )
#undef SW_DECLARATION_TABLE_ROW
        };

        DeclarationCatalogSubsystem()           = default;
        ~DeclarationCatalogSubsystem() override = default;

        DeclarationCatalogSubsystem( const DeclarationCatalogSubsystem& )            = delete;
        DeclarationCatalogSubsystem& operator=( const DeclarationCatalogSubsystem& ) = delete;

        /**
         * @brief 팩 @p packRoot(`mods/velmora_tidecaves` 꼴)의 선언 표를 읽어 올리고, 새로 더한 이름을 @p inoutAdded 뒤에 붙입니다. 표가 없으면 건너뛴다.
         * @return 표가 틀렸거나 같은 이름이 다른 철자로 있으면 오류를 남기고 false 입니다. 그때까지 더한 이름도 @p inoutAdded 에 있다(부르는 쪽이 `removeNames` 로 뺀다).
         */
        [[nodiscard]] static bool declarePack( string_view packRoot, DeclaredNameSet& inoutAdded );
        /**
         * @brief @p inoutAdded 의 이름을 더한 역순으로 뺍니다(자식 태그가 먼저). 빼지 못한 이름은 오류를 남기고 건너뛴다. 끝나면 @p inoutAdded 는 빈다.
         * @details 이미 그 이름을 든 값은 그대로 읽힌다(글자는 이름 풀에 남는다). 그 이름을 새로 읽는 데이터 · 세이브만 선언되지 않은 이름으로 로드 오류다.
         */
        static void removeNames( DeclaredNameSet& inoutAdded );

        SubsystemInitResult     initializeSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
    };
} // namespace sw
