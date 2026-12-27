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
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

// 팩 매니페스트가 적는 선언 표의 목록이다(이름 · 매니페스트의 종류 이름 `<Data type="…">` · 엔진 팩에 없으면 기동과 쿠킹이 멈추는지).
// 표를 더하면 여기 한 줄과 그 표의 코드다 — 카탈로그 `<이름>Catalog`, 더한 이름을 담는 `DeclaredNameSet::_added<이름>Names` 와 그것을 빼는 `removeNames`.
#define SW_DECLARATION_TABLE_LIST( X ) \
    X( Tag, "tags", true )             \
    X( Flag, "flags", false )

namespace sw
{
    /** @brief 팩 매니페스트가 적는 선언 표 하나입니다. */
    struct DeclarationCatalogFile
    {
        const utf8* _pType;                 ///< 매니페스트의 종류 이름(`<Data type="tags">`)
        bool        _bRequiredInEnginePack; ///< 엔진 팩에 없으면 기동 · 쿠킹이 멈춘다
    };

    /** @brief 팩들이 선언 표로 새로 더한 이름입니다(이미 다른 팩이 선언한 이름은 들지 않는다). 더한 차례대로다(태그는 부모가 자식보다 앞). */
    struct DeclaredNameSet
    {
        vector<TagID>    _addedTagNames; ///< 이름은 `SW_DECLARATION_TABLE_LIST` 의 `_added<이름>Names` 꼴이다(읽는 매크로가 붙여 만든다)
        vector<FlagName> _addedFlagNames;

        bool isEmpty() const { return _addedTagNames.empty() && _addedFlagNames.empty(); }
    };

    /**
     * @class DeclarationCatalogSubsystem
     * @brief 팩들의 태그 · 플래그 선언 표를 읽어 올리는 서브시스템입니다. 표가 틀리면 기동을 멈춘다(대신 쓸 표가 없다).
     */
    class SW_API DeclarationCatalogSubsystem : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "DeclarationTable", MemoryTag::Reflection );

        /** @brief 표마다의 종류(`kTagTableFile` — `TagCatalog`, `kFlagTableFile` — `FlagCatalog`)입니다. 종류 이름은 그 에셋 종류 등록(`SW_ASSET_TYPE`)도 이 값을 쓴다. */
#define SW_DECLARATION_TABLE_FILE( id, type, bRequiredInEnginePack ) static constexpr DeclarationCatalogFile k##id##TableFile{ type, bRequiredInEnginePack };
        SW_DECLARATION_TABLE_LIST( SW_DECLARATION_TABLE_FILE )
#undef SW_DECLARATION_TABLE_FILE
        /** @brief 팩마다 읽는 선언 표의 종류입니다. 아무 참조도 표를 가리키지 않으므로 팩 쿠커도 이 목록으로 굽는 팩마다 매니페스트의 그 줄을 담는다. */
        static constexpr DeclarationCatalogFile kTableFiles[] = {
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
