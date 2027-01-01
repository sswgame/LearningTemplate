#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"
#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/Socket/SocketSet.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AppearanceDatabaseInternal
        {
            struct DataFile
            {
                const utf8* _pFileName;
                Requirement _requirement;
            };

            static constexpr DataFile kArrDataFile[] = {
                {               "appearance.slots.xml", Requirement::Required},
                {       "appearance.equipmentsets.xml", Requirement::Optional},
                { AppearanceDatabase::kItemVisualsFile, Requirement::Optional},
                {       "appearance.customization.xml", Requirement::Optional},
                {     "appearance.appearancerules.xml", Requirement::Optional},
                {    "appearance.characterpresets.xml", Requirement::Optional},
                {AppearanceDatabase::kBodyProfilesFile, Requirement::Optional},
                {          "appearance.skinlayers.xml", Requirement::Optional},
            };

            /** @brief 데이터 묶음 하나(문서 루트)를 그 카탈로그의 `load` 로 넘기는 쪽입니다. 카탈로그 읽기는 파일 원문을 받아 오류에 줄을 달므로 여기 둔다. */
            template <typename TContent>
            struct SectionReader
            {
                TContent&            _content;
                const XMLSourceText& _source;
            };
            template <auto pCatalog, typename TContent>
            [[nodiscard]] static bool readSection( SectionReader<TContent>& reader, const XMLNode& node, ValidationContext& context )
            {
                return ( reader._content.*pCatalog ).load( node, context, reader._source );
            }

            /** @brief 어느 외형의 부품 하나라도 @p predicate 를 만족하면 true 입니다. */
            template <typename TPredicate>
            [[nodiscard]] static bool containsPart( const ItemVisualCatalog& visuals, TPredicate predicate )
            {
                return ContainerUtil::containsIf( visuals.getVisuals(), [&predicate]( const ItemVisualDef& visual )
                { return ContainerUtil::containsIf( visual._listPart, predicate ); } );
            }

            /** @brief @p reference 가 가리키는 에셋을 읽어 그 참조를 @p outListHeldAsset 에 더합니다. 빈 참조와 읽지 못한 에셋은 더하지 않습니다. */
            template <typename TAsset>
            static void holdAsset( const AssetRef<TAsset>& reference, vector<shared_ptr<const void>>& outListHeldAsset )
            {
                if ( reference.empty() )
                    return;
                SharedAssetRef<TAsset> asset = SharedAssetCache<TAsset>::loadRetained( reference.path() );
                if ( asset != nullptr )
                    outListHeldAsset.push_back( make_shared<SharedAssetRef<TAsset>>( std::move( asset ) ) );
            }
        };
    } // namespace

    AppearanceDatabase::AppearanceDatabase()
        : _content{}
        , _listHeldAsset{}
        , _reloadedMulticast{}
        , _revision{ 0 }
        , _instanceID{ IdentityToken::make() }
    {
    }

    expected<void, ValidationContext> AppearanceDatabase::applyReloaded( AppearanceDatabase& fresh, bool bRead, const ItemCatalog& itemCatalog )
    {
        // 깨진 파일이 돌고 있는 외형을 지우지 않도록 임시로 읽어 검사하고, 통과한 바로 그 데이터를 옮겨 받는다(다시 읽으면 그 사이 파일이 또 바뀔 수 있다).
        if ( fresh.finishFolderLoad( itemCatalog ) == false || bRead == false )
            return unexpected( fresh.getLoadIssues() );
        _content = std::move( fresh._content );
        ++_revision;
        _reloadedMulticast.broadcast();
        return {};
    }

    Subscription AppearanceDatabase::registerReloaded( const Delegate<void()>& delegate )
    {
        return _reloadedMulticast.add( delegate );
    }

    void AppearanceDatabase::clear()
    {
        _content = Content{};
        _listHeldAsset.clear();
        ++_revision;
    }

    bool AppearanceDatabase::isDataFile( string_view fileName )
    {
        return ContainerUtil::containsIf( AppearanceDatabaseInternal::kArrDataFile, [fileName]( const AppearanceDatabaseInternal::DataFile& file )
        { return fileName == file._pFileName; } );
    }

    bool AppearanceDatabase::loadFromFolder( string_view folder, const ItemCatalog& itemCatalog )
    {
        AppearanceDatabase fresh;
        const bool         bRead = fresh.readFolder( folder );
        return applyLoaded( fresh, bRead, itemCatalog );
    }

    bool AppearanceDatabase::loadFromRetainedFolder( string_view folder, const ItemCatalog& itemCatalog )
    {
        const shared_ptr<const AppearanceFolderRead> pRead = SharedAssetCache<AppearanceFolderRead>::loadRetained( folder ).snapshot();
        AppearanceDatabase                           fresh;
        if ( pRead != nullptr )
            fresh._content = pRead->_database._content; // 베낀다 — 쥐어 둔 것은 읽은 그대로 남아 다음 인스턴스가 다시 받는다
        else
            fresh._content._loadIssues.addError( "Appearance.FolderNotRetained", "%#: 외형 폴더를 읽은 결과를 공유 캐시에서 받지 못했습니다", folder );
        // 피팅 표는 검사(`collectBodyRegions`)가 읽으므로 검사 앞에서 쥔다 — `load` 만 하면 바로 놓여 게임을 시작할 때마다 게임 스레드에서 다시 읽는다.
        vector<shared_ptr<const void>> listHeldAsset;
        for ( const ItemVisualDef& visual : fresh._content._visuals.getVisuals() )
        {
            for ( const AppearancePartDef& part : visual._listPart )
            {
                AppearanceDatabaseInternal::holdAsset( part._fitTables, listHeldAsset );
            }
        }
        if ( applyLoaded( fresh, pRead != nullptr && pRead->_bRead, itemCatalog ) == false )
            return false;
        // 조립은 소켓 · 체형 축 표와 스켈레톤 · 리그 · 스프라이트 클립을 처음 쓰는 자리에서 읽는다(`AppearanceSocketSetCache` · `BodyShape::evaluate` · 컴포넌트의 경로 칸).
        // 게임이 시작할 때 읽어 이 데이터가 쥔다 — 플레이 중 첫 차림이 게임 스레드에서 읽지 않는다. 읽지 못한 것은 로더가 알린다.
        // 공유 캐시의 쥐기에만 맡기지 않는다 — 태그 · 층 바뀜과 도메인 떼기가 그것을 통째로 놓고(`dropRetention`), 남이 먼저 쥔 값은 처음부터 쥐지 않는다.
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            for ( const AppearancePartDef& part : visual._listPart )
            {
                AppearanceDatabaseInternal::holdAsset( part._socketSet, listHeldAsset );
                AppearanceDatabaseInternal::holdAsset( part._bodyShapes, listHeldAsset );
                AppearanceDatabaseInternal::holdAsset( part._skeleton, listHeldAsset );
                AppearanceDatabaseInternal::holdAsset( part._rig, listHeldAsset );
                AppearanceDatabaseInternal::holdAsset( part._spriteAsset, listHeldAsset );
                for ( const AppearancePartVariantDef& variant : part._listVariant )
                {
                    AppearanceDatabaseInternal::holdAsset( variant._skeleton, listHeldAsset );
                    AppearanceDatabaseInternal::holdAsset( variant._spriteAsset, listHeldAsset );
                }
            }
        }
        _listHeldAsset = std::move( listHeldAsset );
        return true;
    }

    bool AppearanceDatabase::applyLoaded( AppearanceDatabase& fresh, bool bRead, const ItemCatalog& itemCatalog )
    {
        // 새 데이터에 읽고 검사를 통과해야 옮긴다(`reloadFromFolder` 와 같은 길). 지면 쓰던 데이터는 그대로 두고 보고만 이번 읽기의 것으로 바꾼다. 부르는 쪽이 그 오류를 보인다.
        if ( fresh.finishFolderLoad( itemCatalog ) == false || bRead == false )
        {
            _content._loadIssues = std::move( fresh._content._loadIssues );
            return false;
        }
        _content = std::move( fresh._content );
        ++_revision;
        return true;
    }

    bool AppearanceFolderRead::loadFromAsset( const AssetID& folderID )
    {
        _bRead = _database.readFolder( folderID.view() );
        return true; // 못 읽은 파일도 결과다(보고가 든다) — false 면 캐시가 값을 버려 받는 쪽이 까닭을 보이지 못한다
    }

    bool AppearanceDatabase::finishFolderLoad( const ItemCatalog& itemCatalog )
    {
        // 몸 부품이 피팅 표를 가리키면 그 표들의 영역이 숨김 영역 이름의 기준이다 — 표가 하나도 없으면 영역을 대조할 근거가 없다(숨김 영역은 피팅 표 없이는 쓰이지 않는다).
        vector<hashed_string> listBodyRegion;
        const bool            bHasFitTables = collectBodyRegions( listBodyRegion );
        return finishLoad( itemCatalog, bHasFitTables ? &listBodyRegion : nullptr );
    }

    bool AppearanceDatabase::readFolder( string_view folder )
    {
        for ( const AppearanceDatabaseInternal::DataFile& file : AppearanceDatabaseInternal::kArrDataFile )
        {
            const string    path = PathUtil::joinPath( folder, file._pFileName );
            XMLDocument     doc;
            AssetReadOrigin origin;
            if ( DataDocumentUtil::loadAsset( doc, AssetID{ path }, &origin ) == false )
            {
                // 없어도 되는 파일은 없을 때만 건너뛴다. 있는데 못 읽거나 깨진 파일은 오류다.
                const bool bSkippable = file._requirement == Requirement::Optional && doc.isLastErrorNotFound();
                if ( bSkippable == false )
                    _content._loadIssues.addError( "Appearance.DataUnreadable", "%#: cannot read appearance data (%#)", path, doc.getLastError() );
                continue;
            }
            // 실패는 각 섹션이 _content._loadIssues 에 오류로 남긴다
            (void)loadSectionFromDocument( doc, origin.empty() ? path : origin.toString() );
        }
        // 프리셋 에셋 — 폴더가 없으면 없는 것이다(선택). 나열은 팩을 아는 `AssetIO` 로 한다(디스크만 훑으면 팩 빌드에서 0개로 읽힌다).
        // 다른 파일(또는 *.characterpresets.xml)과 id 가 겹치면 오류로 남기고 먼저 읽은 것을 둔다. 폴더가 있는데 나열에 실패하면 오류다.
        const string     presetFolder = PathUtil::joinPath( folder, kPresetFolder );
        vector<AssetID>  listPresetFile;
        bool             bPresetsRead = true;
        const ReadResult listing      = AssetIO::collectAssets( AssetID{ presetFolder }, kPresetExtension, listPresetFile );
        if ( listing == ReadResult::Invalid )
        {
            _content._loadIssues.addError( "Appearance.PresetFolderUnreadable", "%#: cannot list the appearance preset folder", presetFolder );
            bPresetsRead = false;
        }
        for ( const AssetID& presetFile : listPresetFile )
        {
            bPresetsRead = readPresetFile( presetFile ) && bPresetsRead; // 검사는 `finishFolderLoad` 가 한 번 한다
        }
        return bPresetsRead;
    }

    bool AppearanceDatabase::collectBodyRegions( vector<hashed_string>& outListRegion )
    {
        outListRegion.clear();
        // 처음 나온 순서를 지키며 중복을 거른다 — 집합이 거르고 목록이 순서를 든다.
        vector<hashed_string>        listTablesPath;
        unordered_set<hashed_string> uniqueSetTablesPath;
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            for ( const AppearancePartDef& part : visual._listPart )
            {
                if ( part._fitTables.empty() == false && uniqueSetTablesPath.insert( part._fitTables.getKey() ).second )
                    listTablesPath.push_back( part._fitTables.getKey() );
            }
        }
        unordered_set<hashed_string> uniqueSetRegion;
        for ( const hashed_string& path : listTablesPath )
        {
            const shared_ptr<const FitTables> tables = SharedAssetCache<FitTables>::load( path.view() ).snapshot();
            if ( tables == nullptr )
            {
                _content._loadIssues.addError( "Appearance.FitTablesUnreadable", "fit tables '%#' cannot be read (the loader logged why)", path.c_str() );
                continue;
            }
            for ( const BodyRegionDef& region : tables->getRegions() )
            {
                if ( uniqueSetRegion.insert( region._name ).second )
                    outListRegion.push_back( region._name );
            }
        }
        return listTablesPath.empty() == false;
    }

    bool AppearanceDatabase::loadPresetFile( const AssetID& presetID )
    {
        const size_t errorCountBefore = _content._loadIssues.getIssues().size();
        if ( readPresetFile( presetID ) == false )
            return false;
        validatePresets();
        return _content._loadIssues.getIssues().size() == errorCountBefore;
    }

    bool AppearanceDatabase::readPresetFile( const AssetID& presetID )
    {
        const string_view path = presetID.view();
        XMLDocument       doc;
        if ( DataDocumentUtil::loadAsset( doc, presetID ) == false )
        {
            _content._loadIssues.addError( "Appearance.DataUnreadable", "%#: cannot read the appearance preset (%#)", path, doc.getLastError() );
            return false;
        }
        ++_revision;
        return _content._presets.loadPresetFromNode( doc.getRoot(), _content._loadIssues, XMLSourceText{ path, doc.getSourceText() } );
    }

    bool AppearanceDatabase::loadSectionFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        if ( DataDocumentUtil::parseData( doc, xmlText, sourceName ) == false )
        {
            _content._loadIssues.addError( "Appearance.DataUnparsable", "%#: cannot parse appearance data (%#)", sourceName, doc.getLastError() );
            return false;
        }
        return loadSectionFromDocument( doc, sourceName );
    }

    bool AppearanceDatabase::loadSectionFromDocument( const XMLDocument& document, string_view sourceName )
    {
        ++_revision;
        using Internal                         = AppearanceDatabaseInternal;
        using Element                          = XMLCatalogElement<Internal::SectionReader<Content>>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::readSection<&Content::_slotCatalog, Content>>( "SlotCatalog" ),
            Element::of<&Internal::readSection<&Content::_sets, Content>>( "EquipmentSetCatalog" ),
            Element::of<&Internal::readSection<&Content::_visuals, Content>>( "ItemVisualCatalog" ),
            Element::of<&Internal::readSection<&Content::_schemas, Content>>( "CustomizationSchemaCatalog" ),
            Element::of<&Internal::readSection<&Content::_rules, Content>>( "AppearanceRuleCatalog" ),
            Element::of<&Internal::readSection<&Content::_presets, Content>>( "CharacterAppearanceCatalog" ),
            Element::of<&Internal::readSection<&Content::_bodyProfiles, Content>>( "BodyProfileCatalog" ),
            Element::of<&Internal::readSection<&Content::_skinLayers, Content>>( "SkinLayerCatalog" ),
        };
        const XMLSourceText              source{ sourceName, document.getSourceText() };
        Internal::SectionReader<Content> reader{ _content, source };
        return XMLElementReadResult::readElement( reader, document.getRoot(), _content._loadIssues, kArrElement, source ).isClean();
    }

    bool AppearanceDatabase::finishLoad( const ItemCatalog& itemCatalog, const vector<hashed_string>* pListKnownBodyRegion )
    {
        _content._pItemCatalog = &itemCatalog;
        if ( _content._slotCatalog.getSlots().empty() )
            _content._loadIssues.addError( "Appearance.SlotTableMissing", "appearance data has no slot table" );
        validateSchemas();
        validateSets();
        validateVisuals( pListKnownBodyRegion );
        validateItems();
        validateRules( pListKnownBodyRegion );
        validatePresets();
        for ( const SkinLayerDef& layer : _content._skinLayers.getLayers() )
        {
            if ( layer._palette.empty() == false && _content._schemas.findPalette( layer._palette ) == nullptr )
                _content._loadIssues.addError( "Appearance.PaletteUnknown", "skin layer '%#' names unknown palette '%#'", layer._id.c_str(), layer._palette.c_str() );
        }
        validateNameHashes();
        ++_revision;
        return _content._loadIssues.hasError() == false;
    }

    const ItemVisualDef* AppearanceDatabase::findItemVisual( const hashed_string& itemID ) const
    {
        const ItemDef* pItem = requireItemCatalog().find( itemID );
        return pItem != nullptr ? _content._visuals.findVisual( pItem->_visualID ) : nullptr;
    }

    bool AppearanceDatabase::canBodyWear( const hashed_string& itemID, const hashed_string& bodyVisual ) const
    {
        const ItemDef* const       pItem   = requireItemCatalog().find( itemID );
        const ItemVisualDef* const pVisual = pItem != nullptr ? _content._visuals.findVisualForBody( pItem->_visualID, bodyVisual ) : nullptr;
        const ItemVisualDef* const pBody   = _content._visuals.findVisual( bodyVisual );
        if ( pVisual == nullptr || pBody == nullptr )
            return true;
        for ( const BodyChannelLayerDef& layer : pVisual->_listBodyChannel )
        {
            if ( layer._bRequired == false )
                continue;
            for ( const AppearancePartDef& part : pBody->_listPart )
            {
                const SharedAssetRef<BodyShapeSet> shapes = part._bodyShapes.load();
                if ( shapes != nullptr && shapes->isUnsupported( layer._name ) )
                    return false;
            }
        }
        return true;
    }

    void AppearanceDatabase::collectSocketPrefabs( vector<hashed_string>& outListPrefab ) const
    {
        outListPrefab.clear();
        unordered_set<hashed_string> uniqueSetPrefab;
        const auto                   addPrefab = [&outListPrefab, &uniqueSetPrefab]( const hashed_string& prefab )
        {
            if ( prefab.empty() == false && uniqueSetPrefab.insert( prefab ).second )
                outListPrefab.push_back( prefab );
        };
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            for ( const AppearancePartDef& part : visual._listPart )
            {
                if ( part._type != AppearancePartType::SocketPrefab )
                    continue;
                addPrefab( part._asset );
                for ( const AppearancePartVariantDef& variant : part._listVariant )
                {
                    addPrefab( variant._asset );
                }
            }
        }
    }

    const ItemCatalog& AppearanceDatabase::requireItemCatalog() const
    {
        if ( _content._pItemCatalog == nullptr ) // 계약 검사다(선택 값이 아니다): 한 번도 읽지 않은 데이터베이스를 읽으면 멈춘다
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        return *_content._pItemCatalog;
    }

    const CustomizationSchemaDef* AppearanceDatabase::findVisualSchema( const ItemVisualDef* pVisual ) const
    {
        return pVisual != nullptr ? _content._schemas.findSchema( pVisual->_customization ) : nullptr;
    }

    bool AppearanceDatabase::isOwnerName( const hashed_string& name ) const
    {
        if ( _content._slotCatalog.hasSlot( name ) )
            return true;
        for ( const CustomizationSchemaDef& schema : _content._schemas.getSchemas() )
        {
            if ( schema.findParameter( name ) != nullptr )
                return true;
        }
        return false;
    }

    bool AppearanceDatabase::isVariantDeclared( const hashed_string& variant ) const
    {
        return AppearanceDatabaseInternal::containsPart( _content._visuals, [&variant]( const AppearancePartDef& part )
        { return part.findVariant( variant ) != nullptr; } );
    }

    bool AppearanceDatabase::isPartDeclared( const hashed_string& part ) const
    {
        return ContainerUtil::containsIf( _content._visuals.getVisuals(), [&part]( const ItemVisualDef& visual )
        { return visual.findPart( part ) != nullptr; } );
    }

    bool AppearanceDatabase::isSectionDeclared( const hashed_string& section ) const
    {
        return AppearanceDatabaseInternal::containsPart( _content._visuals, [&section]( const AppearancePartDef& part )
        { return part.findSection( section ) != nullptr; } );
    }

    void AppearanceDatabase::validateItems()
    {
        const ItemCatalog& itemCatalog = requireItemCatalog();
        for ( const ItemDef& item : itemCatalog.getAll() )
        {
            if ( item._visualID.empty() == false && _content._visuals.findVisual( item._visualID ) == nullptr )
                _content._loadIssues.addError( "Appearance.VisualUnknown", "item '%#' names unknown visual '%#'", item._id.c_str(), item._visualID.c_str() );
            for ( const EquipmentCondition& condition : item._listEquipCondition )
            {
                const bool bSetCondition = condition._type == EquipmentConditionType::SetComplete || condition._type == EquipmentConditionType::SetPieces;
                if ( bSetCondition && _content._sets.hasSet( condition._uniqueID ) == false )
                    _content._loadIssues.addError( "Appearance.SetUnknown", "item '%#' requires unknown set '%#'", item._id.c_str(), condition._uniqueID.c_str() );
            }
        }
        vector<hashed_string> listCycle;
        if ( EquipmentCondition::tryGetConditionCycle( itemCatalog, &_content._sets, listCycle ) )
        {
            StringBuilder<constant::buffer::kMax512> chain;
            StringUtil::appendJoined( chain, listCycle, " -> ", []( const hashed_string& itemID )
            { return itemID.c_str(); } );
            _content._loadIssues.addError( "Appearance.EquipmentConditionCycle", "equip conditions form a cycle: %#", chain.view() );
        }
    }

    void AppearanceDatabase::reportHashClashes( const utf8* pType, const vector<hashed_string>& listName )
    {
        unordered_map<uint32, hashed_string> mapName;
        for ( const hashed_string& name : listName )
        {
            const auto [it, bInserted] = mapName.emplace( CustomizationSchemaDef::toSavedHash( name ), name );
            if ( bInserted == false && it->second != name )
                _content._loadIssues.addError( "Appearance.IDHashClash", "%# '%#' and '%#' share a 32-bit id hash - rename one", pType, it->second.c_str(), name.c_str() );
        }
    }

    void AppearanceDatabase::validateNameHashes()
    {
        // `AppearanceSelection::writeSelection` 이 해시로 싣는 이름들 — 읽는 쪽이 같은 목록에서 해시로 되찾는다(`findByHash`). 매개변수 이름은 스키마 읽기가 본다.
        vector<hashed_string> listName;
        const auto            collect = [&listName]( const auto& listDef, auto member )
        {
            listName.clear();
            for ( const auto& def : listDef )
            {
                listName.push_back( def.*member );
            }
        };
        collect( requireItemCatalog().getAll(), &ItemDef::_id );
        reportHashClashes( "items", listName );
        collect( _content._visuals.getVisuals(), &ItemVisualDef::_id );
        reportHashClashes( "visuals", listName );
        collect( _content._presets.getPresets(), &CharacterAppearanceDef::_id );
        reportHashClashes( "presets", listName );
        collect( _content._schemas.getSchemas(), &CustomizationSchemaDef::_id );
        reportHashClashes( "schemas", listName );
        collect( _content._slotCatalog.getSlots(), &AppearanceSlotDef::_name );
        reportHashClashes( "slots", listName );
        collect( _content._skinLayers.getLayers(), &SkinLayerDef::_id );
        reportHashClashes( "skin layers", listName );
        listName.clear(); // 몸 종류 · 체형 · 얼굴은 열린 이름이라 데이터에 나오는 것 전부가 후보다
        for ( const CharacterAppearanceDef& preset : _content._presets.getPresets() )
        {
            for ( const vector<hashed_string>* pList : { &preset._listBodyType, &preset._listBodyShape, &preset._listFace } )
            {
                listName.insert( listName.end(), pList->begin(), pList->end() );
            }
        }
        for ( const EquipmentSetDef& set : _content._sets.getSets() )
        {
            for ( const EquipmentSetVariantDef& variant : set._listVariant )
            {
                listName.push_back( variant._bodyType );
            }
        }
        reportHashClashes( "body names", listName );
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            collect( visual._listPart, &AppearancePartDef::_name );
            reportHashClashes( "parts", listName );
            collect( visual._listState, &AppearanceStateDef::_name );
            reportHashClashes( "states", listName );
        }
        for ( const CustomizationSchemaDef& schema : _content._schemas.getSchemas() )
        {
            for ( const CustomizationParamDef& param : schema._listParameter )
            {
                collect( param._listChoice, &CustomizationParamDef::OptionDef::_name );
                reportHashClashes( "options", listName );
            }
        }
    }

    void AppearanceDatabase::validateSets()
    {
        for ( const EquipmentSetDef& set : _content._sets.getSets() )
        {
            for ( const EquipmentSetPieceDef& piece : set._listPiece )
            {
                if ( _content._slotCatalog.hasSlot( piece._slot ) == false )
                    _content._loadIssues.addError( "Appearance.SlotUnknown", "set '%#' names unknown slot '%#'", set._id.c_str(), piece._slot.c_str() );
            }
            vector<hashed_string> listItem;
            _content._sets.collectSetItems( set._id, listItem );
            for ( const hashed_string& itemID : listItem )
            {
                if ( requireItemCatalog().find( itemID ) == nullptr )
                    _content._loadIssues.addError( "Appearance.ItemUnknown", "set '%#' names unknown item '%#'", set._id.c_str(), itemID.c_str() );
            }
            if ( set._completeVisual.empty() == false && _content._visuals.findVisual( set._completeVisual ) == nullptr )
                _content._loadIssues.addError( "Appearance.VisualUnknown", "set '%#' complete visual '%#' is unknown", set._id.c_str(), set._completeVisual.c_str() );
        }
        for ( const vector<hashed_string>& listExclusive : _content._sets.getExclusiveGroups() )
        {
            for ( const hashed_string& itemID : listExclusive )
            {
                if ( requireItemCatalog().find( itemID ) == nullptr )
                    _content._loadIssues.addError( "Appearance.ItemUnknown", "<Exclusive> names unknown item '%#'", itemID.c_str() );
            }
        }
        // 태그 수 효과의 상한: 칸 하나에 하나만 끼니, 그 태그를 단 아이템을 받는 칸의 수가 낄 수 있는 최대다.
        for ( const EquipmentTagSetDef& tagSet : _content._sets.getTagSets() )
        {
            const int32 maxWorn = ContainerUtil::countIf( _content._slotCatalog.getSlots(), [&]( const AppearanceSlotDef& slot )
            {
                return ContainerUtil::containsIf( requireItemCatalog().getAll(), [&]( const ItemDef& item )
                { return item._equipSlot == slot._accept && item.hasTagUnder( tagSet._tag ); } );
            } );
            CountTierUtil::forEachProblem( tagSet._listBonus, maxWorn, [&]( const EquipmentSetBonusDef& bonus, const utf8* pReason )
            {
                _content._loadIssues.addError( "Appearance.TagSetBonusTier", "<TagSet tag=\"%#\"> 의 <Bonus count=\"%#\">(그 태그를 낄 수 있는 칸 %# 개): %#", tagSet._tag.c_str(), bonus._count, maxWorn, pReason );
            } );
        }
        // 몸마다 다른 외형(`<ForBody>`)은 있는 외형을 가리키고 한 단계다 — 대응 외형이 다시 대응을 두면 어느 몸에서 멈출지 모른다.
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            for ( const ItemVisualBodyVariant& variant : visual._listBodyVariant )
            {
                const ItemVisualDef* pTarget = _content._visuals.findVisual( variant._visual );
                if ( pTarget == nullptr )
                    _content._loadIssues.addError( "Appearance.VisualUnknown", "visual '%#' <ForBody> names unknown visual '%#'", visual._id.c_str(), variant._visual.c_str() );
                else if ( pTarget->_listBodyVariant.empty() == false )
                    _content._loadIssues.addError( "Appearance.ForBodyChained", "visual '%#' <ForBody> names '%#' which has its own <ForBody> - one step only", visual._id.c_str(), variant._visual.c_str() );
            }
        }
    }

    void AppearanceDatabase::validateVisuals( const vector<hashed_string>* pListKnownBodyRegion )
    {
        for ( const ItemVisualDef& visual : _content._visuals.getVisuals() )
        {
            if ( visual._occupancy.empty() == false && _content._slotCatalog.findOccupancy( visual._occupancy ) == nullptr )
                _content._loadIssues.addError( "Appearance.OccupancyUnknown", "visual '%#' names unknown occupancy '%#'", visual._id.c_str(), visual._occupancy.c_str() );
            const CustomizationSchemaDef* pVisualSchema = visual._customization.empty() ? nullptr : _content._schemas.findSchema( visual._customization );
            if ( visual._customization.empty() == false && pVisualSchema == nullptr )
                _content._loadIssues.addError( "Appearance.SchemaUnknown", "visual '%#' names unknown customization schema '%#'", visual._id.c_str(), visual._customization.c_str() );
            if ( pVisualSchema != nullptr )
                validateSectionTags( *pVisualSchema, visual, string_view( visual._id.c_str(), visual._id.size() ) );
            if ( pListKnownBodyRegion == nullptr )
                continue;
            for ( const AppearancePartDef& part : visual._listPart )
            {
                // 몸은 피팅의 가장 안쪽 겹이어야 옷의 숨김 영역이 그 삼각형을 뺀다 — 표만 있고 피팅 데이터가 없으면 옷 밑의 몸을 통째로 그린다(언리얼 Mutable 의 숨김 마스크와 같은 자리).
                if ( part._fitTables.empty() == false && part._fit.empty() )
                {
                    _content._loadIssues.addError( "Appearance.BodyFitMissing", "visual '%#' part '%#' has fit tables but no fit data - clothes cannot hide the body under them", visual._id.c_str(),
                                                   part._name.c_str() );
                }
                for ( const hashed_string& region : part._listHiddenRegion )
                {
                    if ( VectorUtil::contains( *pListKnownBodyRegion, region ) == false )
                        _content._loadIssues.addError( "Appearance.BodyRegionUnknown", "visual '%#' part '%#' hides unknown body region '%#'", visual._id.c_str(), part._name.c_str(), region.c_str() );
                }
            }
        }
    }

    void AppearanceDatabase::validateSchemas()
    {
        for ( const CustomizationSchemaDef& schema : _content._schemas.getSchemas() )
        {
            for ( const CustomizationParamDef& param : schema._listParameter )
            {
                // 고르기가 추가하는 외형의 주인은 매개변수 이름이다. 슬롯 이름과 겹치면 규칙 대상과 소켓 접두어가 둘 다 가리키게 되어 모호해진다.
                if ( _content._slotCatalog.hasSlot( param._name ) )
                    _content._loadIssues.addError( "Appearance.ParameterNameIsSlot", "schema '%#' parameter '%#' has the name of a slot - owner names must be unique", schema._id.c_str(), param._name.c_str() );
                for ( const CustomizationParamDef::OptionDef& option : param._listChoice )
                {
                    if ( option._visual.empty() == false && _content._visuals.findVisual( option._visual ) == nullptr )
                        _content._loadIssues.addError( "Appearance.VisualUnknown", "schema '%#' option '%#.%#' names unknown visual '%#'", schema._id.c_str(), param._name.c_str(), option._name.c_str(), option._visual.c_str() );
                    if ( option._variant.empty() == false && isVariantDeclared( option._variant ) == false )
                        _content._loadIssues.addError( "Appearance.VisualUndeclared", "schema '%#' option '%#.%#' names variant '%#' no visual declares", schema._id.c_str(), param._name.c_str(), option._name.c_str(), option._variant.c_str() );
                }
                for ( const CustomizationDriveDef& drive : param._listDrive )
                {
                    if ( drive._owner.empty() == false )
                        validateOwnerSectionTags( schema, param, drive );
                }
            }
        }
    }

    void AppearanceDatabase::validateRules( const vector<hashed_string>* pListKnownBodyRegion )
    {
        for ( const AppearanceRuleDef& rule : _content._rules.getRules() )
        {
            for ( const AppearanceRuleDef::Condition& condition : rule._listCondition )
            {
                if ( condition._target.empty() == false && isOwnerName( condition._target ) == false )
                    _content._loadIssues.addError( "Appearance.SlotUnknown", "rule '%#' condition names unknown slot '%#'", rule._id.c_str(), condition._target.c_str() );
            }
            for ( const AppearanceRuleDef::Action& action : rule._listAction )
            {
                if ( action._target.empty() == false && isOwnerName( action._target ) == false )
                    _content._loadIssues.addError( "Appearance.RuleTargetUnknown", "rule '%#' %# names unknown target '%#'", rule._id.c_str(), EnumNameCache::getEnumName( action._type ), action._target.c_str() );
                if ( action._type == AppearanceRuleActionType::ChooseVariant && isVariantDeclared( action._name ) == false )
                    _content._loadIssues.addError( "Appearance.VisualUndeclared", "rule '%#' chooses variant '%#' no visual declares", rule._id.c_str(), action._name.c_str() );
                if ( action._part.empty() == false && isPartDeclared( action._part ) == false )
                    _content._loadIssues.addError( "Appearance.VisualUndeclared", "rule '%#' names part '%#' no visual declares", rule._id.c_str(), action._part.c_str() );
                if ( action._section.empty() == false && isSectionDeclared( action._section ) == false )
                    _content._loadIssues.addError( "Appearance.VisualUndeclared", "rule '%#' names section '%#' no visual part lists", rule._id.c_str(), action._section.c_str() );
                const bool bUnknownBodyRegion = action._type == AppearanceRuleActionType::HideRegion && pListKnownBodyRegion != nullptr && VectorUtil::contains( *pListKnownBodyRegion, action._name ) == false;
                if ( bUnknownBodyRegion )
                    _content._loadIssues.addError( "Appearance.BodyRegionUnknown", "rule '%#' hides unknown body region '%#'", rule._id.c_str(), action._name.c_str() );
            }
        }
    }

    void AppearanceDatabase::validateSectionTags( const CustomizationSchemaDef& schema, const ItemVisualDef& visual, string_view where )
    {
        for ( const CustomizationParamDef& param : schema._listParameter )
        {
            for ( const CustomizationDriveDef& drive : param._listDrive )
            {
                if ( drive._owner.empty() == false )
                    continue; // 구간은 주인 고르기가 낸 외형의 것이다(validateOwnerSectionTags 가 본다)
                for ( const vector<hashed_string>* pList : { &drive._listInclude, &drive._listExclude } )
                {
                    for ( const hashed_string& tag : *pList )
                    {
                        if ( visual.hasSectionTag( tag ) == false )
                        {
                            _content._loadIssues.addError( "Appearance.SectionTagUnknown", "%#: schema '%#' parameter '%#' names section alias/group '%#' visual '%#' does not list", where, schema._id.c_str(), param._name.c_str(),
                                                           tag.c_str(), visual._id.c_str() );
                        }
                    }
                }
            }
        }
    }

    void AppearanceDatabase::validateOwnerSectionTags( const CustomizationSchemaDef& schema, const CustomizationParamDef& param, const CustomizationDriveDef& drive )
    {
        // 주인이 슬롯이면 입은 아이템마다 외형이 달라 로드 때 알 수 없다. 고르기 매개변수가 주인이면 그 선택지 외형 중 하나는 태그를 가져야 한다.
        const CustomizationParamDef* pOwner = schema.findParameter( drive._owner );
        if ( pOwner == nullptr )
            return;
        for ( const vector<hashed_string>* pList : { &drive._listInclude, &drive._listExclude } )
        {
            for ( const hashed_string& tag : *pList )
            {
                const bool bListed = ContainerUtil::containsIf( pOwner->_listChoice, [this, &tag]( const CustomizationParamDef::OptionDef& option )
                {
                    const ItemVisualDef* pVisual = _content._visuals.findVisual( option._visual );
                    return pVisual != nullptr && pVisual->hasSectionTag( tag );
                } );
                if ( bListed == false )
                {
                    _content._loadIssues.addError( "Appearance.SectionTagUnknown", "schema '%#' parameter '%#' names section alias/group '%#' no option visual of '%#' lists", schema._id.c_str(), param._name.c_str(),
                                                   tag.c_str(), drive._owner.c_str() );
                }
            }
        }
    }

    void AppearanceDatabase::validateItemValues( const CustomizationValueSet& values, const hashed_string& schemaID, const utf8* pWhere )
    {
        if ( values.isEmpty() )
            return;
        const CustomizationSchemaDef* pSchema = _content._schemas.findSchema( schemaID );
        if ( pSchema == nullptr )
        {
            _content._loadIssues.addError( "Appearance.ValuesWithoutSchema", "%# sets customization values but has no customization schema", pWhere );
            return;
        }
        for ( const CustomizationValue& value : values.getValues() )
        {
            const CustomizationParamDef* pParam = pSchema->findParameter( value._parameter );
            if ( pParam == nullptr )
                _content._loadIssues.addError( "Appearance.ParameterUnknown", "%# sets unknown parameter '%#' of schema '%#'", pWhere, value._parameter.c_str(), schemaID.c_str() );
            else if ( value._option.empty() == false && pParam->findOption( value._option ) == nullptr )
                _content._loadIssues.addError( "Appearance.OptionUnknown", "%# sets unknown option '%#' of '%#'", pWhere, value._option.c_str(), value._parameter.c_str() );
        }
    }

    void AppearanceDatabase::validateAdultContent( const CharacterAppearanceDef& merged, string_view where )
    {
        const CharacterBodyProfileDef* pProfile = merged._bodyProfile.empty() ? nullptr : _content._bodyProfiles.findProfile( merged._bodyProfile );
        const bool                     bProfile = pProfile != nullptr && pProfile->isAdultOnly();
        const hashed_string*           pBody    = VectorUtil::findIf( merged._listBody, [this]( const hashed_string& body )
        {
            const ItemVisualDef* pVisual = _content._visuals.findVisual( body );
            return pVisual != nullptr && pVisual->_bAdultOnly != SW_FALSE;
        } );
        if ( bProfile == false && pBody == nullptr )
            return;
        // 빠진 값은 성인으로도 아닌 것으로도 채우지 않는다. 데이터를 적은 사람이 정한다.
        const hashed_string& content = bProfile ? merged._bodyProfile : *pBody;
        if ( merged._bAdult.has_value() == false )
            _content._loadIssues.addError( "Appearance.AdultMissing", "%#: 성인 전용 내용 '%#' 을 쓰는데 프리셋과 그 부모에 'adult' 값이 없다", where, content.c_str() );
        else if ( *merged._bAdult == false )
            _content._loadIssues.addError( "Appearance.AdultRequired", "%#: 성인이 아닌 캐릭터가 성인 전용 내용 '%#' 을 쓴다", where, content.c_str() );
    }

    void AppearanceDatabase::validatePresets()
    {
        for ( const CharacterAppearanceDef& preset : _content._presets.getPresets() )
        {
            CharacterAppearanceDef                merged;
            vector<const CharacterAppearanceDef*> listChain;
            if ( preset._parent.empty() == false && _content._presets.findPreset( preset._parent ) == nullptr )
            {
                _content._loadIssues.addError( "Appearance.PresetParentUnknown", "preset '%#' names unknown parent '%#'", preset._id.c_str(), preset._parent.c_str() );
                continue;
            }
            if ( _content._presets.mergeChain( preset._id, merged, listChain ) == false )
            {
                _content._loadIssues.addError( "Appearance.PresetParentCycle", "preset '%#' parent chain forms a cycle", preset._id.c_str() );
                continue;
            }
            fixed_string<constant::buffer::kMax256> where;
            formatstring( where, "preset '%#'", preset._id.c_str() );
            if ( preset._schema.empty() == false && _content._schemas.findSchema( preset._schema ) == nullptr )
                _content._loadIssues.addError( "Appearance.SchemaUnknown", "%# names unknown schema '%#'", where, preset._schema.c_str() );
            if ( preset._bodyProfile.empty() == false && _content._bodyProfiles.findProfile( preset._bodyProfile ) == nullptr )
                _content._loadIssues.addError( "Appearance.BodyProfileUnknown", "%# names unknown body profile '%#'", where, preset._bodyProfile.c_str() );
            for ( const SkinLayerValue& layer : preset._listSkinLayer )
            {
                if ( _content._skinLayers.findLayer( layer._layer ) == nullptr )
                    _content._loadIssues.addError( "Appearance.SkinLayerUnknown", "%# names unknown skin layer '%#'", where, layer._layer.c_str() );
            }
            validateAdultContent( merged, where );
            const CustomizationSchemaDef* pSchema = _content._schemas.findSchema( merged._schema );
            // 몸 외형의 구간 별칭도 캐릭터 스키마의 머티리얼 드라이브(피부 화장 · 홍채 · 머리 색)가 고른다.
            for ( const hashed_string& bodyVisual : merged._listBody )
            {
                const ItemVisualDef* pBody = _content._visuals.findVisual( bodyVisual );
                if ( pSchema != nullptr && pBody != nullptr )
                    validateSectionTags( *pSchema, *pBody, where );
            }
            for ( const CharacterAppearanceValueDef& value : preset._listValue )
            {
                const CustomizationParamDef* pParam = pSchema != nullptr ? pSchema->findParameter( value._parameter ) : nullptr;
                if ( pParam == nullptr )
                {
                    _content._loadIssues.addError( "Appearance.ParameterUnknown", "%# sets unknown parameter '%#'", where, value._parameter.c_str() );
                    continue;
                }
                const bool bOptionType = CustomizationParamDef::isOptionType( pParam->_type );
                if ( CustomizationValueTypeInfo::find( pParam->_type )._isPresetValueFit( value ) == false )
                    _content._loadIssues.addError( "Appearance.ValueDoesNotFit", "%# value '%#' does not fit its %# parameter", where, value._parameter.c_str(), EnumNameCache::getEnumName( pParam->_type ) );
                for ( const hashed_string& option : value._listChoice )
                {
                    if ( bOptionType && pParam->findOption( option ) == nullptr )
                        _content._loadIssues.addError( "Appearance.OptionUnknown", "%# value '%#' names unknown option '%#'", where, value._parameter.c_str(), option.c_str() );
                }
            }
            for ( const hashed_string& setID : preset._listSet )
            {
                if ( _content._sets.hasSet( setID ) == false )
                    _content._loadIssues.addError( "Appearance.SetUnknown", "%# equips unknown set '%#'", where, setID.c_str() );
            }
            for ( const hashed_string& body : preset._listBody )
            {
                if ( _content._visuals.findVisual( body ) == nullptr )
                    _content._loadIssues.addError( "Appearance.BodyVisualUnknown", "%# names unknown body visual '%#'", where, body.c_str() );
            }
            for ( const CharacterAppearanceDef::SlotDef& slot : preset._listSlot )
            {
                if ( _content._slotCatalog.hasSlot( slot._slot ) == false )
                    _content._loadIssues.addError( "Appearance.SlotUnknown", "%# equips unknown slot '%#'", where, slot._slot.c_str() );
                if ( slot._visibleVisual.empty() == false && _content._visuals.findVisual( slot._visibleVisual ) == nullptr )
                    _content._loadIssues.addError( "Appearance.VisualUnknown", "%# slot '%#' shows unknown visual '%#'", where, slot._slot.c_str(), slot._visibleVisual.c_str() );
                for ( const hashed_string& itemID : slot._listItem )
                {
                    const ItemDef*       pItem   = requireItemCatalog().find( itemID );
                    const ItemVisualDef* pVisual = pItem != nullptr ? _content._visuals.findVisual( pItem->_visualID ) : nullptr;
                    if ( pItem == nullptr )
                        _content._loadIssues.addError( "Appearance.ItemUnknown", "%# slot '%#' names unknown item '%#'", where, slot._slot.c_str(), itemID.c_str() );
                    else if ( pVisual != nullptr )
                        validateItemValues( slot._customization, pVisual->_customization, where.c_str() );
                }
            }
        }
    }
} // namespace sw
