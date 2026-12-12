// PackEntryIDPropertiesTest — 쓰는 것만 담는 쿠킹의 항목 id 칸 표(`PackConfig::_cookRules._listEntryIDField`)를 저장소의 데이터와 대조한다(nogpu).
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Config/ConfigFileID.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackConfig.h"
#include "Engine/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "sw/config/ConfigConstants.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace sw
{
    /** @brief 항목 id 칸 예외 한 줄입니다 — 값이 우연히 항목 id 와 같은 칸과 그 이유. */
    REFLECT()
    struct PackEntryIDFieldExemption
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _field;
        PROPERTY( Required )
        string _reason;
    };

    /** @brief 항목 id 칸 예외 표입니다. 이 테스트만 읽는다. */
    REFLECT()
    struct PackEntryIDFieldExemptionTable
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<PackEntryIDFieldExemptionTable> kConfigFile{ "Config/Dev/EntryIDFieldExemptions.json" };

        PROPERTY( Required )
        vector<PackEntryIDFieldExemption> _listExempt;
    };
} // namespace sw

namespace
{
    struct PackEntryIDPropertiesTestUtil
    {
        static constexpr const utf8* kExemptionPath = PackEntryIDFieldExemptionTable::kConfigFile.getPath(); ///< 값이 우연히 항목 id 와 같은 칸(이유와 함께)

        /** @brief 저장소 데이터의 모든 항목 id 와 카탈로그 파일입니다. */
        struct Catalogs
        {
            unordered_set<string> _setID;
        };

        /** @brief 쿠킹하지 않거나 항목을 부르지 않는 자리입니다. 시나리오(자동화 구성은 통째로 담는다)와 에디터 전용 도메인이다. 임포트 원본은 콘텐츠 트리 밖(`Content_Raw/`)이라 훑지 않는다. */
        static bool isSkipped( string_view relativePath )
        {
            return StringUtil::contains( relativePath, "/automation/" ) || StringUtil::startsWith( relativePath, "editor/" );
        }

        static const PackEntryCatalog* findRule( const PackCookRules& rules, string_view relativePath )
        {
            for ( const PackEntryCatalog& rule : rules._listEntryCatalog )
            {
                StringBuilder<constant::buffer::kMax256> suffix;
                suffix.appendFormat( "/%#", rule._path );
                if ( StringUtil::endsWith( relativePath, suffix.view() ) )
                    return &rule;
            }
            return nullptr;
        }

        /** @brief 값의 낱말 중 항목 id 가 있으면 첫 낱말, 없으면 빈 글입니다. */
        static string findIDToken( string_view value, const unordered_set<string>& setID )
        {
            size_t cursor = 0;
            while ( cursor < value.size() )
            {
                const size_t start = value.find_first_not_of( sw::XMLReadUtil::kListSeparators, cursor );
                if ( start == string_view::npos )
                    break;
                const size_t      end   = value.find_first_of( sw::XMLReadUtil::kListSeparators, start );
                const string_view token = value.substr( start, end == string_view::npos ? string_view::npos : end - start );
                if ( ContainerUtil::contains( setID, string( token ) ) )
                    return string( token );
                cursor = end == string_view::npos ? value.size() : end;
            }
            return string{};
        }

        /** @brief 원소의 원문 위치 @p offset 과 그 원소에 적힌 칸 이름 @p name 의 열쇠입니다(`CatalogKey` 칸 집합). */
        static string makeOwnerKey( size_t offset, string_view name )
        {
            StringBuilder<constant::buffer::kMax256> key;
            key.appendFormat( "%#\t%#", static_cast<uint64>( offset ), name );
            return string( key.view() );
        }

        static size_t getOffset( const XMLNode& node ) { return node.getSourceOffset().value_or( string_view::npos ); }

        /** @brief 표에도 예외 표에도 없는 칸이 항목 id 값을 들면 실패로 알립니다. */
        struct Scan
        {
            const PackCookRules&             _rules;
            const unordered_set<string>&     _setID;
            const DataCatalogReferenceRules& _catalogKeys;
            unordered_set<string>            _setAllowed;
            unordered_set<string>            _setKeyField; ///< 이 문서의 `CatalogKey<Tag>` 칸(`makeOwnerKey`) — 형식이 어느 카탈로그를 가리키는지 안다
            string                           _relativePath;
            const PackEntryCatalog*          _pRule;

            /** @brief 문서 @p root 의 `CatalogKey` 칸을 모읍니다. 쿠커(`PackReachGraph`)와 같은 함수로 찾는다. */
            void collectCatalogKeys( const XMLNode& root )
            {
                _setKeyField.clear();
                vector<DataCatalogKeyUse> listUse;
                _catalogKeys.collectKeyUses( root, listUse );
                for ( const DataCatalogKeyUse& use : listUse )
                {
                    const string name = use._bCatalogElement ? DataCatalogReferenceRules::findElementAttribute( *use._pField ) : use._pField->_field;
                    _setKeyField.insert( makeOwnerKey( use._ownerOffset, name ) );
                }
            }

            void expectValue( size_t ownerOffset, string_view field, string_view value ) const
            {
                if ( ContainerUtil::contains( _setAllowed, string( field ) ) || ContainerUtil::contains( _setKeyField, makeOwnerKey( ownerOffset, field ) ) )
                    return;
                const string                             token = findIDToken( value, _setID );
                fixed_string<constant::buffer::kMax1024> text;
                text.assignFormatTruncated( "%#: field '%#' holds catalog entry id '%#' but is neither a CatalogKey<Tag> field nor in _listEntryIDField (Config/Engine/PackConfig.json) - the cook would drop that "
                              "entry's assets. Declare it CatalogKey<Tag>, or if it is not a reference, add it to %#",
                              _relativePath, field, token, kExemptionPath );
                SW_EXPECT_TRUE_MSG( token.empty(), text );
            }

            /** @p parentOffset · @p grandParentOffset 는 칸 주인을 찾는 데 쓴다 — 요소 글의 주인은 부모, 목록 원소(`<_listX><item>id</item></_listX>`)의 주인은 조부모다. */
            void visit( const XMLNode& node, string_view parentName, size_t parentOffset, size_t grandParentOffset, bool bEntry ) const
            {
                for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    if ( bEntry && attribute.isNamed( _pRule->_idAttribute.c_str() ) )
                        continue;
                    expectValue( getOffset( node ), attribute.getName(), attribute.getValue() );
                }
                const string_view name = node.getName();
                if ( StringUtil::isNullOrEmpty( node.getText() ) == false )
                {
                    if ( name == "item" )
                        expectValue( grandParentOffset, parentName, node.getText() );
                    else
                        expectValue( parentOffset, name, node.getText() );
                }
            }

            void traverse( const XMLNode& node, string_view parentName, size_t parentOffset, size_t grandParentOffset, bool bEntry, bool bRoot ) const
            {
                visit( node, parentName, parentOffset, grandParentOffset, bEntry );
                for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
                {
                    if ( StringUtil::isNullOrEmpty( child.getName() ) )
                        continue;
                    const bool bChildEntry = bRoot && _pRule != nullptr && child.isNamed( _pRule->_entryElement.c_str() );
                    traverse( child, node.getName(), getOffset( node ), parentOffset, bChildEntry, false );
                }
            }
        };
    };
    using Util = PackEntryIDPropertiesTestUtil;
} // namespace

/**
 * @brief [PackEntryIDPropertiesTest] 항목 id 를 값으로 드는 칸은 모두 표에 있다 — 표에 없는 칸으로만 불리는 항목의 에셋은 쿠킹이 통과한 채 배포 팩에서 빠진다
 * @details 게이트를 두는 까닭: `CatalogKey<Tag>` 칸은 형식이 카탈로그를 알지만(쿠커가 참조 표의 `<Field>` 줄로 찾는다) 손 형식 칸(`hashed_string` · 글)은 이름뿐이다. 값에서 거꾸로 찾는다.
 *          `CatalogKey` 칸도, 손 칸 표 · 예외 표에도 없는 칸이 id 와 같은 값을 들면 진다. `CatalogKey` 칸은 주인 원소와 칸으로 맞추므로 같은 이름의 손 칸을 덮지 않는다. 카탈로그 줄이 항목을 하나도 못 찾으면 고르기가 조용히 비므로 그것도 진다. 언리얼은 Primary Asset 규칙이 같은 자리다(기억에 의존).
 */
SW_TEST_CASE( PackEntryIDPropertiesTest, EveryFieldHoldingAnEntryIDIsListed )
{
    const expected<PackConfig> loadedConfig = ConfigSubsystem::readConfig( PackConfig::kConfigFile );
    SW_REQUIRE_TRUE( loadedConfig.has_value() );
    PackConfig config = *loadedConfig;
    // 쿠커와 같이 모든 게임 프리셋의 규칙을 엔진 규칙 뒤에 합친다. 게임만 쓰는 손 칸은 그 게임 설정의 `_listEntryIDField` 에 둔다.
    const AbsolutePath   gameConfigFolder = ProcessRoots::get()._project.join( sw::config::kDirRuntimeGamePreset );
    vector<AbsolutePath> listGameConfig;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( gameConfigFolder, ".json", listGameConfig, ScanDepth::TopOnly ) );
    for ( const AbsolutePath& gameConfigPath : listGameConfig )
    {
        GameConfig gameConfig;
        SW_REQUIRE_TRUE( ConfigSubsystem::readConfigFile( gameConfig, gameConfigPath ) == ReadResult::Read );
        const expected<ContentPackList> packs = ContentPackList::load( gameConfig._packRoot.get() );
        SW_REQUIRE_TRUE( packs.has_value() );
        SW_REQUIRE_TRUE( config._cookRules.mergeGameRules( packs->collectGameOwnedPackRoots(), gameConfig._cookRules ) );
    }
    const PackCookRules& rules = config._cookRules;

    const expected<PackEntryIDFieldExemptionTable> exemptions = ConfigSubsystem::readConfig( PackEntryIDFieldExemptionTable::kConfigFile );
    SW_REQUIRE_TRUE( exemptions.has_value() );

    const AbsolutePath   contentRoot = ProcessRoots::get()._content;
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( contentRoot, "", listFile, ScanDepth::Recursive ) );

    // 카탈로그 줄마다 항목 id 를 모은다.
    unordered_set<string> setID;
    for ( const PackEntryCatalog& rule : rules._listEntryCatalog )
    {
        uint32 entryCount = 0;
        for ( const AbsolutePath& file : listFile )
        {
            const AbsolutePath                       normalized = file;
            StringBuilder<constant::buffer::kMax256> suffix;
            suffix.appendFormat( "/%#", rule._path );
            if ( StringUtil::endsWith( normalized.str(), suffix.view() ) == false )
                continue;
            string      text;
            XMLDocument doc;
            SW_REQUIRE_TRUE( FileUtil::readTextFile( normalized, text ).has_value() );
            SW_REQUIRE_TRUE( doc.parse( text, normalized.str() ) );
            for ( XMLNode entry = doc.getRoot().findChild( rule._entryElement.c_str() ); entry.isValid(); entry = entry.findNextSibling( rule._entryElement.c_str() ) )
            {
                const string_view id = entry.getAttributeText( rule._idAttribute.c_str() );
                if ( id.empty() == false )
                {
                    setID.insert( string( id ) );
                    ++entryCount;
                }
            }
        }
        fixed_string<constant::buffer::kMax512> text;
        text.assignFormatTruncated( "the entry catalog row '%#' (%#, <%# %#>) found no entry - the cook would select nothing from it", rule._kind, rule._path, rule._entryElement,
                      rule._idAttribute );
        SW_EXPECT_TRUE_MSG( entryCount > 0u, text );
    }
    SW_REQUIRE_FALSE( setID.empty() );

    // `CatalogKey<Tag>` 칸은 참조 표(리플렉션과 대조된다 — `DataCatalogReferencesTest.FieldTableMatchesReflection`)가 알고, 카탈로그 줄의 종류 이름이 그 표의 항목 종류를 가리킨다.
    DataCatalogReferenceRules catalogKeys;
    SW_REQUIRE_TRUE( catalogKeys.loadFromAsset() );
    for ( const PackEntryCatalog& rule : rules._listEntryCatalog )
    {
        if ( rule._catalogKeyTag.empty() )
            continue;
        const DataCatalogKeyTarget*             pTarget = catalogKeys.findKeyTarget( rule._catalogKeyTag );
        fixed_string<constant::buffer::kMax512> text;
        text.assignFormatTruncated( "the entry catalog row '%#' names CatalogKey tag '%#' whose <CatalogKey> row in %# is missing or points at another element than <%#>", rule._kind,
                      rule._catalogKeyTag, DataCatalogReferenceRules::kTableAssetID, rule._entryElement );
        SW_EXPECT_TRUE_MSG( pTarget != nullptr && pTarget->_entry == rule._entryElement, text );
    }

    Util::Scan scan{ rules, setID, catalogKeys, {}, {}, {}, nullptr };
    scan._setAllowed.insert( "_base" ); // 항목 부모 칸은 고르기가 따로 따라간다(`kEntryBaseAttribute`)
    for ( const PackEntryIDField& field : rules._listEntryIDField )
    {
        scan._setAllowed.insert( field._field );
        fixed_string<constant::buffer::kMax256> text;
        text.assignFormatTruncated( "_listEntryIDField row '%#' names unknown kind '%#'", field._field, field._kind );
        SW_EXPECT_TRUE_MSG( VectorUtil::containsIf( rules._listEntryCatalog, [&field]( const PackEntryCatalog& rule )
        { return rule._kind == field._kind; } ),
                            text );
    }
    for ( const PackEntryIDFieldExemption& exemption : exemptions->_listExempt )
    {
        SW_EXPECT_FALSE( exemption._reason.empty() ); // 예외는 이유와 함께다
        scan._setAllowed.insert( exemption._field );
    }

    // 쿠킹하는 데이터의 모든 칸을 본다.
    uint32 scannedCount = 0;
    for ( const AbsolutePath& file : listFile )
    {
        const AbsolutePath normalized = file;
        if ( StringUtil::endsWith( normalized.str(), ".xml" ) == false || StringUtil::startsWith( normalized.str(), contentRoot.str() ) == false )
            continue;
        string_view relativePath = string_view( normalized.str() ).substr( contentRoot.str().size() );
        if ( relativePath.empty() == false && relativePath.front() == '/' )
            relativePath.remove_prefix( 1 );
        if ( Util::isSkipped( relativePath ) )
            continue;
        string      text;
        XMLDocument doc;
        const bool  bDocumentRead = FileUtil::readTextFile( normalized, text ).has_value() && doc.parse( text, normalized.str() ) && doc.getRoot().isValid();
        if ( bDocumentRead == false )
            continue; // 읽지 못하는 글은 런타임 검증의 몫이다
        scan._relativePath = string( relativePath );
        scan._pRule        = Util::findRule( rules, relativePath );
        scan.collectCatalogKeys( doc.getRoot() );
        scan.traverse( doc.getRoot(), {}, string_view::npos, string_view::npos, false, true );
        ++scannedCount;
    }
    fixed_string<constant::buffer::kMax128> scannedText;
    scannedText.assignFormat( "only %# data files were read - the content root is wrong and this test saw nothing", scannedCount );
    SW_EXPECT_TRUE_MSG( scannedCount > 100u, scannedText );
}

#include "TestPackEntryIDParams.cpp.gen.inl"
