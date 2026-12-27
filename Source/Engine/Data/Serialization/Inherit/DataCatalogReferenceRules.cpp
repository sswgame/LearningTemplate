#include "pch.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/Pack/AssetCookRoot.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementRow.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "sw/config/XMLCatalogRoots.gen.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct DataCatalogReferenceRulesInternal
        {
            static constexpr const utf8* kCatalogElement    = "Catalog";    ///< 표: 카탈로그 루트 하나
            static constexpr const utf8* kReferenceElement  = "Reference";  ///< 표: 참조 한 줄
            static constexpr const utf8* kUniqueElement     = "Unique";     ///< 표: 한 파일 안에서 겹치면 안 되는 값 한 줄
            static constexpr const utf8* kKeyTargetElement  = "CatalogKey"; ///< 표: 항목 종류 한 줄(`CatalogKey<Tag>` 의 Tag → 카탈로그 루트 · 원소)
            static constexpr const utf8* kKeyFieldElement   = "Field";      ///< 표: 카탈로그 키 칸 한 줄(씬 · 프리팹 원소의 칸)
            static constexpr const utf8* kKeyStructElement  = "Struct";     ///< 표: 구조체 칸 한 줄(칸 이름으로 적힌 자식 원소의 형식)
            static constexpr const utf8* kKeyTypeElement    = "Element";    ///< 표: 정의 형식 ↔ 카탈로그 원소 한 줄
            static constexpr const utf8* kKeyDerivedElement = "Derived";    ///< 표: 물려받은 형식 한 줄(바탕의 칸 줄을 따라간다)
            static constexpr const utf8* kCookedElement     = "Cooked";     ///< 표: 팩에 이진 쿠킹본으로 담는 루트 한 줄(`XMLCatalog` 프레임 밖의 것만 — 프레임 루트는 생성 표가 든다)
            static constexpr const utf8* kAnyRoot           = "*";          ///< 표: 루트를 가리지 않는 `<Catalog root>` 값

            /** @brief 표 줄 하나를 `TRow` 로 읽습니다. 칸 · 필수는 `TRow` 의 PROPERTY 이고 오류 id 는 모두 `DataCatalogReferences.RuleInvalid` 입니다. 필수 칸은 빈 글도 거절합니다. */
            template <typename TRow>
            [[nodiscard]] static bool readRow( const XMLNode& row, ValidationContext& issues, TRow& outRow )
            {
                ValidationContext rowIssues;
                auto [made, bRead] = XMLFields::readProperties<TRow>( row, rowIssues );
                for ( const ValidationIssue& issue : rowIssues.getIssues() )
                {
                    issues.addError( "DataCatalogReferences.RuleInvalid", "%#", issue._message );
                }
                bool bValid = bRead;
                if ( bRead )
                {
                    const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                    for ( const PropertyInfo& prop : TRow::StaticType()->getProperties() )
                    {
                        const bool bRequired = prop._metadata->hasFlag( PropertyMetadataFlag::kRequired );
                        if ( bRequired == false || PropertySerializer::formatPropertyText( prop, ObjectAddress{ &made }, context ).empty() == false )
                            continue;
                        issues.addError( "DataCatalogReferences.RuleInvalid", "<%#> needs %#=\"...\"", row.getName(), XMLFields::getAttributeName( prop ) );
                        bValid = false;
                    }
                }
                outRow = std::move( made );
                return bValid;
            }

            /** @brief 원소 경로 글 @p path(`A/B/C`)를 원소 이름 목록으로 나눕니다. 빈 칸은 버린다. */
            static vector<string> splitElementPath( string_view path )
            {
                return StringUtil::splitToStrings( path, "/", StringUtil::kSplitTrimDropEmpty );
            }

            /** @brief 같은 키의 표 줄 @p row 가 두 번 적혔다고 알립니다. 줄을 적힌 그대로(원소와 속성) 보인다. */
            static void reportRepeatedRow( const XMLNode& row, ValidationContext& issues )
            {
                StringBuilder<constant::buffer::kMax256> written;
                written.appendFormat( "<%#", row.getName() );
                for ( XMLAttribute attribute = row.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    written.appendFormat( " %#=\"%#\"", attribute.getName(), attribute.getValue() );
                }
                issues.addError( "DataCatalogReferences.RuleInvalid", "%#> is written twice", written.view() );
            }

            /** @brief 표 줄 하나를 규칙으로 읽습니다. 겹침 줄(`<Unique>`)은 owner · attribute 만 받는다. */
            [[nodiscard]] static bool readRule( const XMLNode& row, string_view rootName, ValidationContext& issues, DataCatalogReferenceRule& outRule )
            {
                const bool bUnique = row.isNamed( kUniqueElement );
                bool       bValid  = true;
                if ( bUnique )
                {
                    DataCatalogUniqueRow uniqueRow;
                    bValid             = readRow( row, issues, uniqueRow );
                    outRule._owner     = std::move( uniqueRow._owner );
                    outRule._attribute = std::move( uniqueRow._attribute );
                }
                else
                {
                    bValid = readRow( row, issues, outRule );
                }
                outRule._rootName      = string( rootName );
                outRule._listOwnerPath = splitElementPath( outRule._owner );
                outRule._bUnique       = bUnique;
                if ( outRule._targetKey.empty() )
                    outRule._targetKey = DataCatalogReferenceRule{}._targetKey;
                if ( bValid && outRule._listOwnerPath.empty() )
                {
                    issues.addError( "DataCatalogReferences.RuleInvalid", "a <%#> of <%#> has an owner path with no element", row.getName(), rootName );
                    bValid = false;
                }
                // 지운 id 는 "없음" 을 요구한다 — 없어도 된다(optional)는 뜻을 함께 적을 자리가 없다.
                if ( outRule._bAbsent && outRule._bOptional )
                {
                    issues.addError( "DataCatalogReferences.RuleInvalid", "a <%#> of <%#> has both absent and optional", row.getName(), rootName );
                    bValid = false;
                }
                // 다른 파일의 원소는 그 파일 루트의 자식이다 — 같은 항목 안(`inEntry`)과 함께 적을 자리가 없다.
                if ( outRule._bInEntry && outRule._fileAttribute.empty() == false )
                {
                    issues.addError( "DataCatalogReferences.RuleInvalid", "a <%#> of <%#> has both inEntry and file", row.getName(), rootName );
                    bValid = false;
                }
                return bValid;
            }

            /** @brief 칸 값 글이 빈 키인지 봅니다 — 키는 `hashed_string` 이라 "None" 철자(대소문자 무시)도 빈 이름으로 읽힌다(쌓인 데이터). */
            static bool isEmptyKeyText( string_view value ) { return value.empty() || StringUtil::equals( value, "None", TextCase::IgnoreCase ); }

            /** @brief 칸 주인 원소 @p owner 의 칸 @p field 값(속성 하나, 또는 같은 이름 자식 원소의 `<item>` · `<entry>` 글)을 @p visit 에 넘깁니다. 빈 키는 적지 않은 것이다. */
            template <typename TVisit>
            static void visitFieldValues( const XMLNode& owner, const string& field, const TVisit& visit )
            {
                const string_view attributeValue = StringUtil::trim( owner.getAttributeText( field.c_str() ) );
                if ( isEmptyKeyText( attributeValue ) == false )
                    visit( attributeValue );
                for ( const XMLNode list : owner.children( field.c_str() ) )
                {
                    for ( const utf8* const pElementName : { kXMLItemTag, kXMLEntryTag } )
                    {
                        for ( const XMLNode item : list.children( pElementName ) )
                        {
                            const string_view value = StringUtil::trim( string_view( item.getText() ) );
                            if ( isEmptyKeyText( value ) == false )
                                visit( value );
                        }
                    }
                }
            }

            /** @brief 값 글 @p value 의 id 들을 @p visit 에 넘깁니다(목록을 나누고, `id:수` 꼴이면 콜론 앞만). */
            template <typename TVisit>
            static void visitIDs( string_view value, bool bNamed, const TVisit& visit )
            {
                for ( string_view token : StringUtil::split( value, XMLReadUtil::kListSeparators, StringUtil::kSplitTrimDropEmpty ) )
                {
                    if ( bNamed )
                    {
                        const size_t colon = token.find( ':' );
                        if ( colon != string_view::npos )
                            token = StringUtil::trim( token.substr( 0, colon ) );
                    }
                    if ( token.empty() == false )
                        visit( token );
                }
            }

            /** @brief @p parent 의 자식 중 규칙의 대상 원소의 id 를 @p outListID 에 정렬해 담습니다(먼저 비운다). */
            static void collectIDs( const XMLNode& parent, const DataCatalogReferenceRule& rule, vector<string_view>& outListID )
            {
                outListID.clear();
                for ( const XMLNode target : parent.children( rule._target.c_str() ) )
                {
                    const string_view id = target.getAttributeText( rule._targetKey.c_str() );
                    if ( id.empty() == false )
                        outListID.push_back( id );
                }
                VectorUtil::sort( outListID );
            }

            /** @brief @p node 아래에서 경로 @p listPath 의 @p depth 번째 원소부터 따라가 끝 원소마다 @p visit 를 부릅니다. */
            template <typename TVisit>
            static void visitOwners( const XMLNode& node, const vector<string>& listPath, size_t depth, const TVisit& visit )
            {
                for ( const XMLNode child : node.children( listPath[depth].c_str() ) )
                {
                    if ( depth + 1 == listPath.size() )
                        visit( child );
                    else
                        visitOwners( child, listPath, depth + 1, visit );
                }
            }

            /** @brief 규칙 @p rule 이 루트 @p rootName 의 문서에 걸리면 true 입니다(`root="*"` 는 어느 루트에나 걸린다). */
            static bool isRuleForRoot( const DataCatalogReferenceRule& rule, string_view rootName ) { return rule._rootName == kAnyRoot || rule._rootName == rootName; }

            /** @brief 글 @p text 에 원소 `<name` 이 적혔으면 true 입니다(뒤가 이름의 끝인 자리만). */
            static bool isElementMentioned( string_view text, const string& name )
            {
                StringBuilder<constant::buffer::kMax128> openingBuilder;
                openingBuilder.appendFormat( "<%#", name );
                const string_view opening = openingBuilder.view();
                for ( size_t at = text.find( opening ); at != string_view::npos; at = text.find( opening, at + 1 ) )
                {
                    const size_t after = at + opening.size();
                    if ( after >= text.size() )
                        return false;
                    const utf8 next     = text[after];
                    const bool bNameEnd = next == '>' || next == '/' || next == ' ' || next == '\t' || next == '\r' || next == '\n';
                    if ( bNameEnd )
                        return true;
                }
                return false;
            }
        };
    } // namespace

    DataCatalogReferenceRules::DataCatalogReferenceRules()
        : _listRule{}
        , _listKeyTarget{}
        , _listKeyField{}
        , _listKeyStruct{}
        , _listKeyElement{}
        , _listKeyDerived{}
        , _listCookedRoot{}
    {
        // `XMLCatalog` 프레임의 루트는 선언(`kXMLRootName`)을 configure 가 구운 표에서 온다 — 표 글의 `<Cooked>` 는 프레임 밖 루트만 적고, 프레임 루트를 다시 적으면 겹친 줄이다.
        for ( const utf8* const* ppRoot = config::kArrXMLCatalogRoot; *ppRoot != nullptr; ++ppRoot )
        {
            _listCookedRoot.push_back( string( *ppRoot ) );
        }
    }

    /**
     * @class DataCatalogReferenceCacheSubsystem
     * @brief 마지막으로 푼 규칙 표와 그 글입니다. 카탈로그 하나를 읽을 때마다 표를 다시 풀면 미니게임 정의 수십 개를 읽는 허브 시작과 편집기 프레임이 할당 수만 번이 됐다.
     * @details 글을 매번 읽는 것은 그대로다(쿠킹 작업의 입력 기록). 글이 같으면 푼 표를 나눠 주고, 다르면 다시 푼다. 칸이 없는 실행(엔진 서브시스템 없이 도는 도구)은 늘 푼다. 단위 테스트는 헤드리스 엔진 위에서 돌아 칸이 있다(`LoadSharesTheParsedTable`).
     */
    class DataCatalogReferenceCacheSubsystem final : public Subsystem
    {
    public:
        SpinLock                                            _spinLock;
        string _text                                        SW_GUARDED_BY( _spinLock ){};
        shared_ptr<const DataCatalogReferenceRules> _pRules SW_GUARDED_BY( _spinLock ){}; ///< `_text` 를 푼 결과(`_text` 가 비면 아직 없다)

        SW_SUBSYSTEM_NAME( "DataCatalogReferenceCacheSubsystem", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( DataCatalogReferenceCacheSubsystem, Optional, HostOnly );
    };

    shared_ptr<const DataCatalogReferenceRules> DataCatalogReferenceRules::load()
    {
        string text;
        if ( AssetIO::readTextAsset( AssetID{ kTableAssetID }, text ) == false )
        {
            SW_LOG_ERROR_ID( "DataCatalogReferences.TableUnreadable", "Catalog reference rule table '%#' could not be read", kTableAssetID );
            return nullptr;
        }
        DataCatalogReferenceCacheSubsystem* const pCache = engine::findSubsystem<DataCatalogReferenceCacheSubsystem>();
        if ( pCache != nullptr )
        {
            ScopedLock<SpinLock> lock{ pCache->_spinLock };
            if ( pCache->_pRules != nullptr && pCache->_text == text )
                return pCache->_pRules;
        }
        // 푸는 일은 잠금 밖에서 한다 — 스핀 잠금은 짧은 잎 잠금이다. 둘이 같은 글을 동시에 풀면 나중 것이 칸을 덮을 뿐 값은 같다.
        shared_ptr<DataCatalogReferenceRules> pParsed = sw::make_shared<DataCatalogReferenceRules>();
        if ( pParsed->loadFromDetachedText( text, kTableAssetID ) == false )
            return nullptr; // 깨진 표는 담아 두지 않는다 - 다음 호출이 다시 풀어 같은 오류를 낸다
        if ( pCache != nullptr )
        {
            ScopedLock<SpinLock> lock{ pCache->_spinLock };
            pCache->_pRules = pParsed;
            pCache->_text   = std::move( text );
        }
        return pParsed;
    }

    SW_ENGINE_SUBSYSTEM_SLOT( DataCatalogReferenceCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( DataCatalogReferenceCacheSubsystem, Shared, engine::kDefaultSubsystemFactory );

    bool DataCatalogReferenceRules::loadFromDetachedText( string_view tableText, string_view sourceName )
    {
        return StagedRead::into( *this, [&]( DataCatalogReferenceRules& staged )
        { return staged.readTable( tableText, sourceName ); } );
    }

    struct DataCatalogReferenceRules::TableReader
    {
        using Internal = DataCatalogReferenceRulesInternal;

        DataCatalogReferenceRules& _rules;
        XMLSourceText              _source;
        string_view                _rootName{}; ///< 읽고 있는 `<Catalog root>` 의 루트 이름

        /** @brief 키 표 줄 @p row 에서 읽은 @p made 를 @p inoutList 에 더합니다. @p isSame 이 참인 줄이 이미 있으면 두 번 적힌 줄이다. */
        template <typename TRow, typename TSame>
        [[nodiscard]] static bool addRow( const XMLNode& row, ValidationContext& issues, vector<TRow>& inoutList, TRow made, const TSame& isSame )
        {
            if ( ContainerUtil::containsIf( inoutList, [&made, &isSame]( const TRow& other )
            { return isSame( other, made ); } ) )
            {
                Internal::reportRepeatedRow( row, issues );
                return false;
            }
            inoutList.push_back( std::move( made ) );
            return true;
        }

        [[nodiscard]] bool readKeyTarget( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogKeyTarget made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            if ( made._targetKey.empty() )
                made._targetKey = DataCatalogKeyTarget{}._targetKey;
            return addRow( row, issues, _rules._listKeyTarget, std::move( made ), []( const DataCatalogKeyTarget& a, const DataCatalogKeyTarget& b )
            { return a._tag == b._tag; } );
        }

        [[nodiscard]] bool readKeyField( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogKeyField made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            return addRow( row, issues, _rules._listKeyField, std::move( made ), []( const DataCatalogKeyField& a, const DataCatalogKeyField& b )
            { return a._owner == b._owner && a._field == b._field; } );
        }

        [[nodiscard]] bool readKeyStruct( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogKeyStruct made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            return addRow( row, issues, _rules._listKeyStruct, std::move( made ), []( const DataCatalogKeyStruct& a, const DataCatalogKeyStruct& b )
            { return a._owner == b._owner && a._field == b._field; } );
        }

        /** @brief 한 정의가 여러 자리에 놓이면 줄도 여럿이라(메크 무기) 세 속성이 모두 같을 때만 겹친 줄이다. */
        [[nodiscard]] bool readKeyElement( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogKeyElement made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            return addRow( row, issues, _rules._listKeyElement, std::move( made ), []( const DataCatalogKeyElement& a, const DataCatalogKeyElement& b )
            { return a._type == b._type && a._catalog == b._catalog && a._path == b._path; } );
        }

        [[nodiscard]] bool readCooked( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogRootRow made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            return addRow( row, issues, _rules._listCookedRoot, std::move( made._root ), []( const string& a, const string& b )
            { return a == b; } );
        }

        [[nodiscard]] bool readKeyDerived( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogKeyDerived made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            return addRow( row, issues, _rules._listKeyDerived, std::move( made ), []( const DataCatalogKeyDerived& a, const DataCatalogKeyDerived& b )
            { return a._type == b._type; } );
        }

        /** @brief `<Catalog root>` 하나와 그 아래 `<Reference>` · `<Unique>` 줄을 읽습니다. */
        [[nodiscard]] bool readCatalog( const XMLNode& catalog, ValidationContext& issues )
        {
            DataCatalogRootRow rootRow;
            if ( Internal::readRow( catalog, issues, rootRow ) == false )
                return false;
            // `_rootName` 은 원문 글을 가리키는 보기라 읽은 사본이 아니라 원소의 글을 잡는다
            _rootName                      = catalog.getAttributeText( XMLFields::getFieldAttributeName( rootRow, rootRow._root ).c_str() );
            using Row                      = XMLElementRow<TableReader>;
            static constexpr Row kArrRow[] = {
                Row::of<&TableReader::readRule>( Internal::kReferenceElement ),
                Row::of<&TableReader::readRule>( Internal::kUniqueElement ),
            };
            return XMLElementReadResult::readChildren( *this, catalog, issues, kArrRow, _source ).isClean();
        }

        [[nodiscard]] bool readRule( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogReferenceRule rule;
            if ( Internal::readRule( row, _rootName, issues, rule ) == false )
                return false;
            _rules._listRule.push_back( std::move( rule ) );
            return true;
        }
    };

    bool DataCatalogReferenceRules::readTable( string_view tableText, string_view sourceName )
    {
        using Internal = DataCatalogReferenceRulesInternal;
        XMLDocument doc;
        if ( doc.parse( tableText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "DataCatalogReferences.TableInvalid", "Catalog reference rule table '%#' could not be parsed: %#", sourceName, doc.getLastError() );
            return false;
        }
        using Row                      = XMLElementRow<TableReader>;
        static constexpr Row kArrRow[] = {
            Row::of<&TableReader::readKeyTarget>( Internal::kKeyTargetElement ),
            Row::of<&TableReader::readKeyField>( Internal::kKeyFieldElement ),
            Row::of<&TableReader::readKeyStruct>( Internal::kKeyStructElement ),
            Row::of<&TableReader::readKeyElement>( Internal::kKeyTypeElement ),
            Row::of<&TableReader::readCooked>( Internal::kCookedElement ),
            Row::of<&TableReader::readKeyDerived>( Internal::kKeyDerivedElement ),
            Row::of<&TableReader::readCatalog>( Internal::kCatalogElement ),
        };
        ValidationContext issues( sourceName );
        TableReader       reader{ *this, XMLSourceText::make( doc ) };
        XMLElementReadResult::readChildren( reader, doc.getRoot(), issues, kArrRow, reader._source ).relayTo( issues );
        // 칸 줄의 종류는 표에 있어야 한다 — 없으면 쿠커가 그 칸을 어느 카탈로그와 대조할지 모른다.
        for ( const DataCatalogKeyField& field : _listKeyField )
        {
            if ( findKeyTarget( field._tag ) == nullptr )
            {
                issues.addError( "DataCatalogReferences.RuleInvalid", "<%# owner=\"%#\" field=\"%#\"> names tag '%#', which has no <%#> row", Internal::kKeyFieldElement, field._owner,
                                 field._field, field._tag, Internal::kKeyTargetElement );
            }
        }
        // 바탕을 따라가다 자기에게 돌아오면 대조가 끝나지 않는다 — 형식마다 바탕은 하나라 줄 수만큼 올라가면 끝나야 한다.
        for ( const DataCatalogKeyDerived& row : _listKeyDerived )
        {
            const DataCatalogKeyDerived* pStep = &row;
            for ( size_t step = 0; pStep != nullptr && step < _listKeyDerived.size(); ++step )
            {
                pStep = findKeyDerived( pStep->_base );
            }
            if ( pStep != nullptr )
                issues.addError( "DataCatalogReferences.RuleInvalid", "<%# type=\"%#\"> derives from itself", Internal::kKeyDerivedElement, row._type );
        }
        return issues.report(); // 깨진 표는 옮기지 않는다(`loadFromDetachedText`). 반만 읽은 표로 검사하지 않게
    }

    const DataCatalogKeyStruct* DataCatalogReferenceRules::findKeyStruct( string_view owner, string_view field ) const
    {
        return VectorUtil::findIf( _listKeyStruct, [owner, field]( const DataCatalogKeyStruct& row )
        { return row._owner == owner && row._field == field; } );
    }

    const DataCatalogKeyDerived* DataCatalogReferenceRules::findKeyDerived( string_view type ) const
    {
        return VectorUtil::findIf( _listKeyDerived, [type]( const DataCatalogKeyDerived& row )
        { return row._type == type; } );
    }

    const DataCatalogKeyElement* DataCatalogReferenceRules::findKeyElement( string_view type ) const
    {
        return VectorUtil::findIf( _listKeyElement, [type]( const DataCatalogKeyElement& row )
        { return row._type == type; } );
    }

    string DataCatalogReferenceRules::findElementAttribute( const DataCatalogKeyField& field )
    {
        if ( field._attribute.empty() == false )
            return field._attribute;
        // 쿠커는 리플렉션을 못 보지만 철자 규칙은 `XMLFields::getAttributeName` 이 부르는 Core 함수 하나다. 표 줄이 리플렉션과 맞는지는 FieldTableMatchesReflection 이 본다.
        return ReflectionNameUtil::makePropertyAttributeName( field._field );
    }

    void DataCatalogReferenceRules::collectEntryIDs( const XMLNode& root, const DataCatalogKeyTarget& target, vector<string_view>& inoutListID )
    {
        const vector<string> listPath = DataCatalogReferenceRulesInternal::splitElementPath( target._entry );
        if ( listPath.empty() )
            return;
        // 항목 하나짜리 파일(루트가 항목 원소 — 에디터가 내보낸 `*.appearance.xml`, 런타임 `AppearanceDatabase::loadPresetFile` 이 읽는 꼴)도 그 항목을 정의한다.
        // 카탈로그 루트만 보면 에디터 콤보 · 쿠커 키 검사가 런타임이 읽는 항목을 모른다.
        if ( listPath.size() == 1 && listPath[0] == string_view( root.getName() ) )
        {
            const string_view id = root.getAttributeText( target._targetKey.c_str() );
            if ( id.empty() == false )
                inoutListID.push_back( id );
            return;
        }
        if ( target._catalog != string_view( root.getName() ) )
            return;
        DataCatalogReferenceRulesInternal::visitOwners( root, listPath, 0, [&]( const XMLNode& entry )
        {
            const string_view id = entry.getAttributeText( target._targetKey.c_str() );
            if ( id.empty() == false )
                inoutListID.push_back( id );
        } );
    }

    const DataCatalogKeyTarget* DataCatalogReferenceRules::findKeyTarget( string_view tag ) const
    {
        return VectorUtil::findIf( _listKeyTarget, [tag]( const DataCatalogKeyTarget& target )
        { return target._tag == tag; } );
    }

    const DataCatalogKeyField* DataCatalogReferenceRules::findKeyField( string_view owner, string_view field ) const
    {
        return VectorUtil::findIf( _listKeyField, [owner, field]( const DataCatalogKeyField& row )
        { return row._owner == owner && row._field == field; } );
    }

    bool DataCatalogReferenceRules::hasRulesFor( string_view rootName ) const
    {
        return ContainerUtil::containsIf( _listRule, [rootName]( const DataCatalogReferenceRule& rule )
        { return DataCatalogReferenceRulesInternal::isRuleForRoot( rule, rootName ); } );
    }

    bool DataCatalogReferenceRules::isCookedRoot( string_view rootName ) const
    {
        return ContainerUtil::containsIf( _listCookedRoot, [rootName]( const string& root )
        { return root == rootName; } );
    }

    bool DataCatalogReferenceRules::isCookedRootMentioned( string_view text ) const
    {
        return ContainerUtil::containsIf( _listCookedRoot, [text]( const string& root )
        { return DataCatalogReferenceRulesInternal::isElementMentioned( text, root ); } );
    }

    bool DataCatalogReferenceRules::isRootMentioned( string_view text ) const
    {
        using Internal = DataCatalogReferenceRulesInternal;
        return ContainerUtil::containsIf( _listRule, [text]( const DataCatalogReferenceRule& rule )
        {
            // 루트를 가리지 않는 줄은 루트 이름으로 거를 수 없다 — 그 줄이 보는 항목 원소가 적힌 글을 고른다.
            return Internal::isElementMentioned( text, rule._rootName == Internal::kAnyRoot ? rule._listOwnerPath[0] : rule._rootName );
        } );
    }

    bool DataCatalogReferenceRules::validateDocument( const XMLNode& root, ValidationContext& issues ) const
    {
        using Internal             = DataCatalogReferenceRulesInternal;
        const string_view rootName = root.getName();
        bool              bValid   = true;
        for ( const DataCatalogReferenceRule& rule : _listRule )
        {
            if ( Internal::isRuleForRoot( rule, rootName ) == false )
                continue;
            if ( rule._bUnique )
            {
                bValid = validateUnique( root, rule, issues ) && bValid;
                continue;
            }
            // 가리킬 수 있는 id — 정렬해 두고 이진 검색한다(항목 수십 · 수백). 항목 안 참조(`inEntry`)는 항목마다 다시 모은다.
            // 다른 파일의 원소(`file`)는 루트가 적은 에셋을 펼쳐 읽어 그 루트에서 모은다 — 루트가 적지 않았으면 이 줄은 보지 않는다(파일 이름이 필수인지는 읽는 코드가 안다).
            vector<string_view> listTargetID;
            XMLDocument         targetDoc;
            string_view         targetFile;
            if ( rule._fileAttribute.empty() == false )
            {
                targetFile = root.getAttributeText( rule._fileAttribute.c_str() );
                if ( targetFile.empty() )
                    continue;
                // 파일 칸은 참조 글이다(GUID · 경로) — 풀리지 않으면 읽지 못한 것과 같은 오류다.
                const expected<AssetReferenceTarget> target  = AssetIndex::readReferenceText( targetFile );
                const bool                           bLoaded = target.has_value() && targetDoc.loadAsset( AssetID{ target->_path } );
                if ( bLoaded == false )
                {
                    issues.addError( "XMLCatalog.ReferenceFileUnreadable", "%#=\"%#\" could not be read - <%#> references cannot be checked and the catalog does not load",
                                     rule._fileAttribute.c_str(), targetFile, rule._target.c_str() );
                    bValid = false;
                    continue;
                }
                Internal::collectIDs( targetDoc.getRoot(), rule, listTargetID );
            }
            else if ( rule._bInEntry == false )
            {
                Internal::collectIDs( root, rule, listTargetID );
            }
            for ( const XMLNode entry : root.children( rule._listOwnerPath[0].c_str() ) )
            {
                if ( rule._bInEntry )
                    Internal::collectIDs( entry, rule, listTargetID );
                const string_view entryID      = entry.getAttributeText( "id" );
                const string_view ownerName    = entryID.empty() ? string_view{ entry.getName() } : entryID;
                const auto        validateNode = [&]( const XMLNode& owner )
                {
                    string_view value = owner.getAttributeText( rule._attribute.c_str() );
                    if ( value.empty() && rule._defaultAttribute.empty() == false )
                        value = owner.getAttributeText( rule._defaultAttribute.c_str() );
                    Internal::visitIDs( value, rule._bNamed, [&]( string_view id )
                    {
                        const bool bFound = std::binary_search( listTargetID.begin(), listTargetID.end(), id );
                        if ( rule._bAbsent )
                        {
                            if ( bFound == false )
                                return; // 지운 id 다 — 그래야 한다
                            issues.addError( "XMLCatalog.RemovedIDStillPresent", "<%#> '%#' %#=\"%#\" must name a removed <%#>, but this catalog still has it - the catalog does not load",
                                             owner.getName(), ownerName, rule._attribute.c_str(), id, rule._target.c_str() );
                            bValid = false;
                            return;
                        }
                        if ( bFound )
                            return;
                        if ( rule._bOptional )
                        {
                            issues.addWarning( "XMLCatalog.UnknownOptionalReference", "<%#> '%#' %#=\"%#\" names no <%#> in this file - the optional link is left out", owner.getName(),
                                               ownerName, rule._attribute.c_str(), id, rule._target.c_str() );
                            return;
                        }
                        issues.addError( "XMLCatalog.UnknownReference", "<%#> '%#' %#=\"%#\" names an unknown <%#>%#%# - the catalog does not load", owner.getName(), ownerName,
                                         rule._attribute.c_str(), id, rule._target.c_str(), targetFile.empty() ? "" : " in ", targetFile );
                        bValid = false;
                    } );
                };
                if ( rule._listOwnerPath.size() == 1 )
                    validateNode( entry );
                else
                    Internal::visitOwners( entry, rule._listOwnerPath, 1, validateNode );
            }
        }
        return bValid;
    }

    bool DataCatalogReferenceRules::validateUnique( const XMLNode& root, const DataCatalogReferenceRule& rule, ValidationContext& issues )
    {
        unordered_set<string_view> uniqueSeen; // 줄마다 본 값 목록을 훑지 않는다(카탈로그 줄 수의 제곱). 값은 문서가 든 글이다
        bool                       bValid       = true;
        const auto                 validateNode = [&]( const XMLNode& owner )
        {
            const string_view value = owner.getAttributeText( rule._attribute.c_str() );
            if ( value.empty() )
                return; // 빈 값은 그 원소의 읽기가 오류로 알린다
            if ( uniqueSeen.insert( value ).second == false )
            {
                issues.addError( "XMLCatalog.DuplicateID", "<%#> %#=\"%#\" is written twice in one file - the catalog does not load", owner.getName(), rule._attribute.c_str(), value );
                bValid = false;
            }
        };
        for ( const XMLNode entry : root.children( rule._listOwnerPath[0].c_str() ) )
        {
            if ( rule._listOwnerPath.size() == 1 )
                validateNode( entry );
            else
                DataCatalogReferenceRulesInternal::visitOwners( entry, rule._listOwnerPath, 1, validateNode );
        }
        return bValid;
    }

    bool DataCatalogReferenceRules::validateDocumentAndReport( const XMLNode& root, string_view sourceName ) const
    {
        ValidationContext issues( sourceName );
        const bool        bValid = validateDocument( root, issues );
        (void)issues.report();
        return bValid;
    }

    // ------------------------------------------------------------------------------
    // DataCatalogKeyCheck
    // ------------------------------------------------------------------------------
    DataCatalogKeyCheck::DataCatalogKeyCheck( const DataCatalogReferenceRules& rules )
        : _rules{ rules }
        , _mapTagID{}
        , _listUse{}
    {
    }

    bool DataCatalogKeyCheck::isMentioned( string_view text ) const
    {
        // 표마다 이름 칸만 다르다 — 칸 포인터를 받아 한 식으로 훑는다.
        const auto isMentionedIn = [text]( const auto& listRow, const auto pNameField )
        {
            return ContainerUtil::containsIf( listRow, [text, pNameField]( const auto& row )
            { return DataCatalogReferenceRulesInternal::isElementMentioned( text, row.*pNameField ); } );
        };
        return isMentionedIn( _rules.getKeyTargets(), &DataCatalogKeyTarget::_catalog ) || isMentionedIn( _rules.getFieldRows(), &DataCatalogKeyField::_owner ) || isMentionedIn( _rules.getStructRows(), &DataCatalogKeyStruct::_owner ) || isMentionedIn( _rules.getDerivedRows(), &DataCatalogKeyDerived::_type ) || isMentionedIn( _rules.getElementRows(), &DataCatalogKeyElement::_catalog );
    }

    void DataCatalogKeyCheck::addDocument( const XMLNode& root, string_view sourceName )
    {
        vector<string_view> listID;
        for ( const DataCatalogKeyTarget& target : _rules.getKeyTargets() )
        {
            listID.clear();
            DataCatalogReferenceRules::collectEntryIDs( root, target, listID );
            unordered_set<string>& uniqueID = _mapTagID[target._tag];
            for ( const string_view id : listID )
            {
                uniqueID.insert( string( id ) );
            }
        }
        vector<DataCatalogKeyUse> listUse;
        _rules.collectKeyUses( root, listUse );
        for ( const DataCatalogKeyUse& use : listUse )
        {
            _listUse.push_back( KeyUse{ use._pField->_tag, string( use._id ), string( sourceName ), use._pField->_owner, use._pField->_field } );
        }
    }

    void DataCatalogReferenceRules::collectKeyUses( const XMLNode& root, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        const string_view rootName = root.getName();
        // 카탈로그 정의의 키 칸(무기 → 탄)은 정의 원소(`<Element>`)에서 속성으로 찾는다.
        for ( const DataCatalogKeyElement& element : _listKeyElement )
        {
            if ( element._catalog != rootName )
                continue;
            const vector<string> listPath = DataCatalogReferenceRulesInternal::splitElementPath( element._path );
            if ( listPath.empty() == false )
            {
                DataCatalogReferenceRulesInternal::visitOwners( root, listPath, 0, [&]( const XMLNode& node )
                { collectTypedUses( node, element._type, true, inoutListUse ); } );
            }
        }
        collectUses( root, inoutListUse );
    }

    void DataCatalogReferenceRules::collectUses( const XMLNode& node, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        collectTypedUses( node, node.getName(), false, inoutListUse );
        for ( const XMLNode child : node.children() )
        {
            if ( child.isElement() )
                collectUses( child, inoutListUse );
        }
    }

    void DataCatalogReferenceRules::collectTypedUses( const XMLNode& node, string_view typeName, bool bCatalogElement, vector<DataCatalogKeyUse>& inoutListUse ) const
    {
        using Internal           = DataCatalogReferenceRulesInternal;
        const size_t ownerOffset = node.getSourceOffset().value_or( string_view::npos );
        for ( const DataCatalogKeyField& field : _listKeyField )
        {
            if ( field._owner != typeName )
                continue;
            const auto addUse = [&]( string_view id )
            {
                if ( Internal::isEmptyKeyText( id ) == false )
                    inoutListUse.push_back( DataCatalogKeyUse{ &field, ownerOffset, id, bCatalogElement } );
            };
            if ( bCatalogElement )
            {
                const string attribute = findElementAttribute( field );
                Internal::visitIDs( node.getAttributeText( attribute.c_str() ), false, addUse ); // `XMLFields` 목록은 쉼표 목록이다
            }
            else
            {
                Internal::visitFieldValues( node, field._field, addUse );
            }
        }
        // 물려받은 형식이면 바탕의 칸 줄도 이 원소의 것이다(원소 이름은 가장 아래 형식이다).
        const DataCatalogKeyDerived* pDerived = findKeyDerived( typeName );
        if ( pDerived != nullptr )
            collectTypedUses( node, pDerived->_base, bCatalogElement, inoutListUse );
        // 구조체 칸 하나는 칸 이름의 원소로 적힌다. 일반 순회는 원소 이름이 칸 이름이라 주인을 못 찾으므로 그 원소를 칸 형식으로 다시 본다.
        if ( bCatalogElement )
            return;
        for ( const DataCatalogKeyStruct& row : _listKeyStruct )
        {
            if ( row._owner != typeName )
                continue;
            for ( const XMLNode child : node.children( row._field.c_str() ) )
            {
                collectTypedUses( child, row._type, false, inoutListUse );
            }
        }
    }

    bool DataCatalogKeyCheck::validate() const
    {
        bool bValid = true;
        for ( const KeyUse& use : _listUse )
        {
            const auto mapIter = _mapTagID.find( use._tag );
            if ( mapIter != _mapTagID.end() && ContainerUtil::contains( mapIter->second, use._id ) )
                continue;
            const DataCatalogKeyTarget* pTarget = _rules.findKeyTarget( use._tag );
            SW_LOG_ERROR_ID( "DataCatalogKey.UnknownEntry", "%#: <%#> %#=\"%#\" names no <%#> in any <%#> being cooked (rules in %#)", use._sourceName, use._owner, use._field, use._id,
                             pTarget != nullptr ? pTarget->_entry.c_str() : use._tag.c_str(), pTarget != nullptr ? pTarget->_catalog.c_str() : "?", DataCatalogReferenceRules::kTableAssetID );
            bValid = false;
        }
        return bValid;
    }
} // namespace sw

// 표는 코드가 이름으로 읽는다 — 배포 런타임의 카탈로그 읽기도 같은 검사를 하므로 엔진 팩에 담는다.
SW_ASSET_COOK_ROOT( DataCatalogReferenceTable, ::sw::DataCatalogReferenceRules::kTableAssetID );
