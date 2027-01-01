/**
 * @file AppearanceDatabase.h
 * @brief 외형 데이터 한 벌입니다. 슬롯 테이블, 장비 세트, 아이템 외형, 꾸미기 스키마, 외형 규칙, 캐릭터 프리셋을 읽고 서로의 이름을 대조합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceRuleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/EquipmentSetCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SlotCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    class ItemCatalog;
    class XMLDocument;

    /**
     * @class AppearanceDatabase
     * @brief 외형 데이터 폴더 하나(`<게임>/definitions/appearance/`)를 읽습니다. 파일 하나가 한 종류이고, 루트 원소 이름으로 종류를 구분합니다.
     * @details 파일은 다음과 같다. `*.slots.xml`(`SlotCatalog`, 반드시 필요), `*.equipmentsets.xml`(`EquipmentSetCatalog`), `*.itemvisuals.xml`(`ItemVisualCatalog`),
     *          `*.customization.xml`(`CustomizationSchemaCatalog`), `*.appearancerules.xml`(`AppearanceRuleCatalog`), `*.characterpresets.xml`(`CharacterAppearanceCatalog`),
     *          `*.bodyprofiles.xml`(`CharacterBodyProfileCatalog`: 지글 · 주름 · 동공 · 체액 · 기본 몸 채널), `*.skinlayers.xml`(`SkinLayerCatalog`: 화장 · 문신 층 종류).
     *          프리셋은 에셋 파일 하나에 하나씩도 둘 수 있다. `presets/` 아래의 `*.appearance.xml`(루트 `<CharacterAppearance>`)을 `*.characterpresets.xml` 뒤에 읽는다.
     *          캐릭터 편집 창이 내보내는 곳이고(언리얼과 유니티의 프리셋 에셋에 해당), 씬의 `CharacterAppearanceComponent` 는 그 id 를 가리킨다.
     *          모두 읽은 뒤 `finishLoad` 가 알 수 없는 이름(슬롯, 세트, 아이템, 외형, 스키마, 매개변수, 항목, 변형, 부품, 부모)과 장착 조건 순환, 프리셋 부모 순환을 오류로 모은다.
     *          파일을 고쳐 다시 읽으면 `getRevision` 이 늘어나고, 외형 상태(`CharacterAppearanceState`)가 외형을 다시 해석한다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API AppearanceDatabase
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 프리셋 에셋 폴더(외형 폴더 아래 이름)와 파일 끝입니다. 캐릭터 편집 창이 같은 위치와 이름으로 내보냅니다. */
        static constexpr const utf8* kPresetFolder    = "presets";
        static constexpr const utf8* kPresetExtension = ".appearance.xml";

        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "appearance";
        /** @brief 외형 폴더 안 아이템 외형 · 몸 프로필 파일의 이름입니다. 읽는 파일 표(`isDataFile`)와 두 파일만 따로 여는 캐릭터 편집기가 함께 쓴다. */
        static constexpr const utf8* kItemVisualsFile  = "appearance.itemvisuals.xml";
        static constexpr const utf8* kBodyProfilesFile = "appearance.bodyprofiles.xml";

        AppearanceDatabase();
        /** @brief 복사하지 않는다 — `getInstanceID` 가 이 객체 하나를 가리켜야 한다(외형 상태가 데이터가 바뀌었는지 알아보는 표). */
        AppearanceDatabase( const AppearanceDatabase& )            = delete;
        AppearanceDatabase& operator=( const AppearanceDatabase& ) = delete;

        /**
         * @brief 폴더의 데이터를 모두 읽고 검사합니다. 오류가 없으면 true 입니다. @p itemCatalog 는 소유하지 않고 참조만 하므로 데이터보다 오래 살아 있어야 합니다. 아이템 없는 외형 데이터는 없다(빈 카탈로그를 넘긴다).
         * @details 지면 읽던 데이터는 부르기 전 그대로이고 `getLoadIssues` 만 이번 읽기의 보고입니다. 구독자에게는 알리지 않는다(`reloadFromFolder` 가 알린다).
         */
        [[nodiscard]] bool loadFromFolder( string_view folder, const ItemCatalog& itemCatalog );
        /**
         * @brief `loadFromFolder` 와 같되 폴더를 읽은 결과(검사 전, `AppearanceFolderRead`)를 공유 캐시가 쥐어 둡니다 — 읽은 파일이 그대로면 다시 읽지 않고 베낍니다. 게임 스레드에서 부릅니다.
         * @details 게임 인스턴스가 다시 설 때마다 같은 폴더(8 파일)를 읽던 자리다(`SharedAssetCache::loadRetained`). 검사는 늘 지금 @p itemCatalog 와 피팅 표로 다시 한다 —
         *          쥐어 두는 것은 파일에서 온 것뿐이라 아이템 · 피팅 표가 바뀌어도 낡지 않는다. 받은 데이터는 사본이라 이 객체를 고쳐도(프리셋 올리기 · 다시 읽기) 쥐어 둔 것은 읽은 그대로다.
         *          에디터 · 종류 검사 · 테스트는 `loadFromFolder` 로 늘 새로 읽는다.
         *          검사를 통과하면 부품의 소켓 · 체형 축 표와 스켈레톤 · 리그 · 스프라이트 클립도 읽어 이 객체가 쥔다 — 플레이 중 첫 조립이 게임 스레드에서 읽지 않는다.
         */
        [[nodiscard]] bool loadFromRetainedFolder( string_view folder, const ItemCatalog& itemCatalog );
        /** @brief @p fileName 이 `loadFromFolder` 가 읽는 파일 표에 있으면 true 입니다(쿠킹 표 `_listEntryCatalog` 와 대조하는 테스트가 본다). */
        [[nodiscard]] static bool isDataFile( string_view fileName );
        /** @brief 데이터 한 덩어리를 읽습니다. 루트 원소로 종류를 정하며, 테스트와 미리보기에 씁니다. 검사는 `finishLoad` 에서 합니다. */
        [[nodiscard]] bool loadSectionFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 프리셋 에셋 파일 하나(`*.appearance.xml`)를 읽어 더하거나 같은 파일에서 읽었던 같은 id 를 바꾸고 프리셋을 다시 검사합니다. 다른 곳에서 읽은 id 와 겹치면 오류입니다. 새 오류가 없으면 true 입니다.
         * @details 폴더를 읽을 때 `presets/` 의 파일마다 부르고, 에디터가 내보낸 파일을 실행 중인 데이터에 올릴 때도 부른다(`getRevision` 이 오른다).
         */
        [[nodiscard]] bool loadPresetFile( const AssetID& presetID );
        void               clear();
        /**
         * @brief `loadFromFolder` 의 읽기 몫 — 폴더의 데이터 · 프리셋 파일을 읽어 담습니다(검사 없음). 이 객체만 만지므로 새로 만든 객체라면 워커에서 부른다(합성 읽기는 로드 워커가 부르는 길이다).
         * @return 프리셋을 모두 읽었으면 true 입니다. 데이터 파일의 오류는 보고에 모인다.
         */
        [[nodiscard]] bool readFolder( string_view folder );
        /**
         * @brief `readFolder` 로 채운 @p fresh 를 검사하고(게임 스레드 — 피팅 표 캐시 · 아이템 카탈로그를 본다) 통과하면 통째로 옮겨 받고 구독자에게 알립니다. `reloadFromFolder` 의 뒤 절반이다.
         * @param bRead @p fresh 의 `readFolder` 결과입니다.
         */
        [[nodiscard]] expected<void, ValidationContext> applyReloaded( AppearanceDatabase& fresh, bool bRead, const ItemCatalog& itemCatalog );
        /** @brief 다시 읽은 뒤(`reloadFromFolder` 성공) 부를 델리게이트를 겁니다. 외형 컴포넌트가 다시 조립합니다. 돌려준 구독이 사라지면 뗍니다. */
        [[nodiscard]] Subscription registerReloaded( const Delegate<void()>& delegate );

        const SlotCatalog&                 getSlotCatalog() const { return _content._slotCatalog; }
        const EquipmentSetCatalog&         getSets() const { return _content._sets; }
        const ItemVisualCatalog&           getVisuals() const { return _content._visuals; }
        const CustomizationSchemaCatalog&  getSchemas() const { return _content._schemas; }
        const AppearanceRuleCatalog&       getRules() const { return _content._rules; }
        const CharacterAppearanceCatalog&  getPresets() const { return _content._presets; }
        const CharacterBodyProfileCatalog& getBodyProfiles() const { return _content._bodyProfiles; }
        const SkinLayerCatalog&            getSkinLayers() const { return _content._skinLayers; }
        /** @brief 읽을 때 받은 아이템 카탈로그입니다. 한 번도 읽지 않은(`loadFromFolder` · `finishLoad` 를 부르지 않은) 데이터베이스에서 부르면 계약 위반으로 멈춘다. */
        const ItemCatalog& requireItemCatalog() const;
        /** @brief 읽기 · 검사 결과입니다. 쌓기만 하고 로그는 내지 않는다. 읽는 끝(게임 시작 · 핫 리로드 · 에셋 로더)이 `report` 하고, 캐릭터 편집기는 상태 줄에 보인다. */
        const ValidationContext& getLoadIssues() const { return _content._loadIssues; }
        uint32                   getRevision() const { return _revision; }
        /**
         * @brief 이 객체의 정체성 토큰입니다(`IdentityToken` — 만들 때마다 새 토큰, 든 쪽이 있는 동안 주소가 다른 객체에 다시 쓰이지 않는다).
         * @details 외형 상태(`CharacterAppearanceState`)는 데이터베이스를 포인터로 들지 않고 이 토큰만 들어 "같은 데이터인가" 를 알아본다. 서비스가 먼저 내려가도 허공을 가리키는 포인터가 남지 않는다.
         */
        const IdentityToken& getInstanceID() const { return _instanceID; }

        /** @brief 아이템의 외형입니다. 형상 변경이 없을 때의 외형이며, 없으면 nullptr 입니다. */
        const ItemVisualDef* findItemVisual( const hashed_string& itemID ) const;
        /**
         * @brief 몸 외형 @p bodyVisual 이 아이템 @p itemID 를 입을 수 있는지입니다.
         * @details 그 몸이 입을 외형(`<ForBody>` 포함)이 꼭 필요하다고 적은 채널(`<BodyChannel required>`)을 몸의 체형 데이터가 받지 않는다고 적었으면(`<Unsupported>`) 못 입는다.
         */
        bool canBodyWear( const hashed_string& itemID, const hashed_string& bodyVisual ) const;
        /** @brief 외형 @p pVisual 이 쓰는 꾸미기 스키마입니다. 외형이 없거나 스키마가 없으면 nullptr 입니다. */
        const CustomizationSchemaDef* findVisualSchema( const ItemVisualDef* pVisual ) const;
        /** @brief 아이템 @p itemID 의 외형이 쓰는 꾸미기 스키마입니다(아이템 → 외형 → 스키마). 어느 하나라도 없으면 nullptr 입니다. */
        const CustomizationSchemaDef* findItemSchema( const hashed_string& itemID ) const { return findVisualSchema( findItemVisual( itemID ) ); }
        /**
         * @brief 아이템 외형의 소켓 부품(변형 포함)이 가리키는 프리팹을 처음 나온 순서로 중복 없이 모읍니다. 게임이 시작할 때 미리 요청해, 처음 그 무기를 든 프레임이 디스크를 읽지 않게 합니다.
         * @details 꾸미기 부착(`CustomizationParamDef::OptionDef::_asset`)은 담지 않는다 — 조립이 부착을 스폰하지 않는다.
         */
        void collectSocketPrefabs( vector<hashed_string>& outListPrefab ) const;

    private:
        /** @brief 파일 하나(@p document, 출처 이름 @p sourceName)를 루트 이름의 카탈로그로 읽습니다. 여러 파일이 한 문맥에 쌓이므로 표에는 경로와 그 문서의 원문을 함께 넘긴다. */
        [[nodiscard]] bool loadSectionFromDocument( const XMLDocument& document, string_view sourceName );
        /** @brief 프리셋 에셋 파일 하나를 읽어 카탈로그에 더합니다(검사 없음). 읽지 못하면 false 이고 오류는 `_loadIssues` 에 있습니다. */
        [[nodiscard]] bool readPresetFile( const AssetID& presetID );
        /**
         * @brief 몸 부품이 가리키는 피팅 표(`fitTables`)들의 영역 이름을 모읍니다. 읽지 못한 표는 오류로 남깁니다.
         * @return 피팅 표를 가리키는 부품이 하나라도 있으면 true 입니다(그때만 숨김 영역 이름을 대조한다).
         */
        [[nodiscard]] bool collectBodyRegions( vector<hashed_string>& outListRegion );
        /** @brief `readFolder` 뒤의 검사입니다(피팅 표의 몸 영역 · `finishLoad`). 오류가 없으면 true 입니다. */
        [[nodiscard]] bool finishFolderLoad( const ItemCatalog& itemCatalog );
        /**
         * @brief 폴더를 읽어 채운 @p fresh 를 검사하고 통과하면 통째로 옮겨 받습니다(`loadFromFolder` · `loadFromRetainedFolder` 의 뒤 절반 — 구독자에게 알리지 않는다).
         * @param bRead @p fresh 의 `readFolder` 결과입니다. 지면 쓰던 데이터는 그대로이고 보고만 이번 읽기의 것으로 바뀝니다.
         */
        [[nodiscard]] bool applyLoaded( AppearanceDatabase& fresh, bool bRead, const ItemCatalog& itemCatalog );
        /** @brief 공유 코드와 네트워크가 32 비트 해시로 싣는 이름들(@p pType — 로그에 적는다)에 해시가 겹치는 두 이름이 있으면 오류로 남깁니다. */
        void reportHashClashes( const utf8* pType, const vector<hashed_string>& listName );
        /** @brief 공유 코드 · 네트워크가 해시로 싣는 이름 목록마다 겹침을 봅니다. */
        void validateNameHashes();
        void validateItems();
        void validateSets();
        void validateVisuals( const vector<hashed_string>* pListKnownBodyRegion );
        void validateSchemas();
        void validateRules( const vector<hashed_string>* pListKnownBodyRegion );
        void validatePresets();
        /** @brief 부모와 합친 프리셋 @p merged 가 성인 전용 내용(의상 손상 · 지글이 있는 몸 프로필, `adultOnly` 몸)을 쓰면 `adult="true"` 여야 합니다. 값이 없거나 false 면 오류로 남깁니다. */
        void validateAdultContent( const CharacterAppearanceDef& merged, string_view where );
        /** @brief 머티리얼 드라이브의 `include` · `exclude` 가 외형 @p visual 의 구간 이름 · 별칭 · 묶음인지 봅니다(없는 별칭은 오류 — 조용히 아무 구간도 칠하지 않게). */
        void validateSectionTags( const CustomizationSchemaDef& schema, const ItemVisualDef& visual, string_view where );
        /** @brief 주인(@p drive 의 `owner`)이 고르기 매개변수면 그 선택지 외형 중 하나가 `include` · `exclude` 태그를 가져야 합니다. */
        void validateOwnerSectionTags( const CustomizationSchemaDef& schema, const CustomizationParamDef& param, const CustomizationDriveDef& drive );
        void validateItemValues( const CustomizationValueSet& values, const hashed_string& schemaID, const utf8* pWhere );
        bool isVariantDeclared( const hashed_string& variant ) const;
        bool isPartDeclared( const hashed_string& part ) const;
        bool isSectionDeclared( const hashed_string& section ) const;
        /** @brief 이름이 외형 주인(슬롯 또는 어떤 스키마의 매개변수)이면 true 입니다. */
        bool isOwnerName( const hashed_string& name ) const;
        /**
         * @brief 읽은 데이터끼리 이름을 대조합니다. 오류가 없으면 true 입니다.
         * @param pListKnownBodyRegion 몸 영역 테이블(피팅 데이터)의 이름 목록입니다. 주면 숨김 영역 이름도 대조합니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool finishLoad( const ItemCatalog& itemCatalog, const vector<hashed_string>* pListKnownBodyRegion = nullptr );

    private:
        /** @brief 읽은 데이터 전부입니다. 다시 읽기는 새로 읽은 것을 통째로 옮겨 받는다 — 칸 하나를 빠뜨리거나 반쯤 바뀐 데이터가 보일 수 없다. */
        struct Content
        {
            SlotCatalog                 _slotCatalog{};
            EquipmentSetCatalog         _sets{};
            ItemVisualCatalog           _visuals{};
            CustomizationSchemaCatalog  _schemas{};
            AppearanceRuleCatalog       _rules{};
            CharacterAppearanceCatalog  _presets{};
            CharacterBodyProfileCatalog _bodyProfiles{};
            SkinLayerCatalog            _skinLayers{};
            ValidationContext           _loadIssues{};
            const ItemCatalog*          _pItemCatalog{ nullptr }; ///< 읽을 때 빌린 카탈로그다. 첫 읽기 전에만 nullptr 이고 `requireItemCatalog` 가 그때 멈춘다
        };

        Content                        _content;
        vector<shared_ptr<const void>> _listHeldAsset; ///< 부품이 가리키는 에셋의 참조(`SharedAssetRef` — 다시 읽히면 새 판을 따라간다). `loadFromRetainedFolder` 만 채운다
        MulticastDelegate<void()>      _reloadedMulticast;
        uint32                         _revision;
        IdentityToken                  _instanceID;
    };

    /**
     * @struct AppearanceFolderRead
     * @brief 외형 폴더 하나를 읽은 그대로입니다(검사 전). 공유 캐시가 쥐어 두는 종류이고 열쇠는 폴더 id 다(`AppearanceDatabase::loadFromRetainedFolder` 만 받는다).
     * @details 검사를 마친 데이터베이스를 쥐어 두지 않는 까닭: 검사는 아이템 카탈로그 · 피팅 표(남이 쥔 공유 에셋)를 봐서, 그것까지 쥐면 그쪽이 바뀔 때마다 낡음을 따져야 한다.
     *          못 읽은 파일도 결과다 — 보고(`getLoadIssues`)가 들어 있어 읽기는 늘 값을 돌려준다.
     */
    struct SW_GAME_API AppearanceFolderRead
    {
        /** @brief 이 에셋 종류입니다(파일 규칙 없이 공유 캐시로만 찾는다 — 등록은 `AppearanceDataRegistration.cpp`). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makeCacheOnly( "AppearanceFolderRead", {} );

        AppearanceDatabase _database{};     ///< `readFolder` 만 한 데이터
        bool               _bRead{ false }; ///< 프리셋을 모두 읽었다(`readFolder` 의 결과)

        /** @brief 폴더 @p folderID 를 읽습니다(`AppearanceDatabase::readFolder`). 늘 true 입니다 — 읽기 오류는 보고에 든다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& folderID );
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, AppearanceFolderRead );
} // namespace sw
