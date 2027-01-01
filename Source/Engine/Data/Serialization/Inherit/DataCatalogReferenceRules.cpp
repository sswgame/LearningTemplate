#include "pch.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/ClosestName.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/Pack/AssetCookRoot.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementPath.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "sw/config/XMLCatalogRoots.gen.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <algorithm>

namespace sw
{
    /** @brief 겹침 줄(`<Unique>`)의 칸입니다. `<Reference>` 와 달리 owner · attribute 만 받는다. */
    REFLECT()
    struct DataCatalogUniqueRow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _owner;
        PROPERTY( Required )
        string _attribute;
    };

    /** @brief 루트 이름 한 칸을 받는 줄입니다(`<Catalog root>` · `<Cooked root>`). */
    REFLECT()
    struct DataCatalogRootRow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _root;
    };

    namespace
    {
        struct DataCatalogReferenceRulesInternal
        {
            static constexpr const utf8* kCatalogElement   = "Catalog";   ///< 표: 카탈로그 루트 하나
            static constexpr const utf8* kReferenceElement = "Reference"; ///< 표: 참조 한 줄
            static constexpr const utf8* kUniqueElement    = "Unique";    ///< 표: 한 파일 안에서 겹치면 안 되는 값 한 줄
            static constexpr const utf8* kCookedElement    = "Cooked";    ///< 표: 팩에 이진 쿠킹본으로 담는 루트 한 줄(`XMLCatalog` 프레임 밖의 것만 — 프레임 루트는 생성 표가 든다)

            /**
             * @brief 표 줄 하나를 `TRow` 로 읽습니다. 칸 · 필수는 `TRow` 의 PROPERTY 이고 오류 id 는 모두 `DataCatalogReferences.RuleInvalid` 입니다. 필수 칸은 빈 글도 거절합니다.
             * @param pfnOtherChild 줄의 자식 원소를 이어 읽는 곳만 밝힌다(`XMLFields::readProperties` 와 같다).
             */
            template <typename TRow>
            [[nodiscard]] static bool readRow( const XMLNode& row, ValidationContext& issues, TRow& outRow, XMLFields::AcceptAttributeFunction pfnOtherChild = nullptr )
            {
                ValidationContext rowIssues;
                auto [made, bRead] = XMLFields::readProperties<TRow>( row, rowIssues, nullptr, pfnOtherChild );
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
                        const bool bRequired = prop._metadata->hasFlag( PropertyMetadataFlag::Required );
                        if ( bRequired == false || PropertySerializer::formatPropertyText( prop, ObjectAddress{ &made }, context ).empty() == false )
                            continue;
                        issues.addError( "DataCatalogReferences.RuleInvalid", "<%#> needs %#=\"...\"", row.getName(), XMLFields::getAttributeName( prop ) );
                        bValid = false;
                    }
                }
                outRow = std::move( made );
                return bValid;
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
                outRule._listOwnerPath = XMLElementPath::split( outRule._owner );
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
                return bValid;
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

            /** @brief 규칙 @p rule 이 루트 @p rootName 의 문서에 걸리면 true 입니다(`root="*"` 는 어느 루트에나 걸린다). */
            static bool isRuleForRoot( const DataCatalogReferenceRule& rule, string_view rootName ) { return rule._rootName == DataCatalogReferenceRule::kAnyRoot || rule._rootName == rootName; }
        };
    } // namespace

    DataCatalogReferenceRules::DataCatalogReferenceRules()
        : _listRule{}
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
        spin_lock                                           _spinLock;
        string _text                                        SW_GUARDED_BY( _spinLock ){};
        shared_ptr<const DataCatalogReferenceRules> _pRules SW_GUARDED_BY( _spinLock ){}; ///< `_text` 를 푼 결과(`_text` 가 비면 아직 없다)

        SW_SUBSYSTEM_NAME( "DataCatalogReferenceCacheSubsystem", MemoryTag::EngineMisc );

        SW_SUBSYSTEM_SLOT( DataCatalogReferenceCacheSubsystem, Optional, HostOnly );
    };

    shared_ptr<const DataCatalogReferenceRules> DataCatalogReferenceRules::load()
    {
        string text;
        if ( AssetIO::readTextAssetOrLog( AssetID{ kTableAssetID }, "카탈로그 참조 규칙 표", text ) == false )
            return nullptr;
        DataCatalogReferenceCacheSubsystem* const pCache = engine::EngineScopeUtil::findSubsystem<DataCatalogReferenceCacheSubsystem>();
        if ( pCache != nullptr )
        {
            scoped_lock<spin_lock> lock{ pCache->_spinLock };
            if ( pCache->_pRules != nullptr && pCache->_text == text )
                return pCache->_pRules;
        }
        // 푸는 일은 잠금 밖에서 한다 — 스핀 잠금은 짧은 잎 잠금이다. 둘이 같은 글을 동시에 풀면 나중 것이 칸을 덮을 뿐 값은 같다.
        shared_ptr<DataCatalogReferenceRules> pParsed = sw::make_shared<DataCatalogReferenceRules>();
        if ( pParsed->loadFromDetachedText( text, kTableAssetID ) == false )
            return nullptr; // 깨진 표는 담아 두지 않는다 - 다음 호출이 다시 풀어 같은 오류를 낸다
        if ( pCache != nullptr )
        {
            scoped_lock<spin_lock> lock{ pCache->_spinLock };
            pCache->_pRules = pParsed;
            pCache->_text   = std::move( text );
        }
        return pParsed;
    }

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

        [[nodiscard]] bool readCooked( const XMLNode& row, ValidationContext& issues )
        {
            DataCatalogRootRow made;
            if ( Internal::readRow( row, issues, made ) == false )
                return false;
            if ( VectorUtil::contains( _rules._listCookedRoot, made._root ) )
            {
                issues.addError( "DataCatalogReferences.RuleInvalid", "<%# root=\"%#\"> is written twice", Internal::kCookedElement, made._root );
                return false;
            }
            _rules._listCookedRoot.push_back( std::move( made._root ) );
            return true;
        }

        /** @brief `<Catalog root>` 하나와 그 아래 `<Reference>` · `<Unique>` 줄을 읽습니다. */
        [[nodiscard]] bool readCatalog( const XMLNode& catalog, ValidationContext& issues )
        {
            DataCatalogRootRow rootRow;
            if ( Internal::readRow( catalog, issues, rootRow, &XMLFields::isChildReadByCaller ) == false )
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
            Row::of<&TableReader::readCooked>( Internal::kCookedElement ),
            Row::of<&TableReader::readCatalog>( Internal::kCatalogElement ),
        };
        ValidationContext issues( sourceName );
        TableReader       reader{ *this, XMLSourceText::make( doc ) };
        XMLElementReadResult::readChildren( reader, doc.getRoot(), issues, kArrRow, reader._source ).relayTo( issues );
        return issues.report(); // 깨진 표는 옮기지 않는다(`loadFromDetachedText`). 반만 읽은 표로 검사하지 않게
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
            vector<string_view> listTargetID;
            if ( rule._bInEntry == false )
                Internal::collectIDs( root, rule, listTargetID );
            for ( const XMLNode entry : root.children( rule._listOwnerPath[0].c_str() ) )
            {
                if ( rule._bInEntry )
                    Internal::collectIDs( entry, rule, listTargetID );
                const string_view entryID      = entry.getAttributeText( "id" );
                const string_view ownerName    = entryID.empty() ? string_view{ entry.getName() } : entryID;
                const auto        validateNode = [&]( const XMLNode& owner )
                {
                    StringUtil::forEachToken( owner.getAttributeText( rule._attribute.c_str() ), XMLReadUtil::kListSeparators, [&]( string_view id )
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
                        const string hint = ClosestName::makeHintFrom( id, listTargetID );
                        if ( rule._bOptional )
                        {
                            issues.addWarning( "XMLCatalog.UnknownOptionalReference", "<%#> '%#' %#=\"%#\" names no <%#> in this file - the optional link is left out%#",
                                               owner.getName(), ownerName, rule._attribute.c_str(), id, rule._target.c_str(), hint );
                            return;
                        }
                        issues.addError( "XMLCatalog.UnknownReference", "<%#> '%#' %#=\"%#\" names an unknown <%#> - the catalog does not load%#", owner.getName(), ownerName,
                                         rule._attribute.c_str(), id, rule._target.c_str(), hint );
                        bValid = false;
                    } );
                };
                if ( rule._listOwnerPath.size() == 1 )
                    validateNode( entry );
                else
                    XMLElementPath::visit( entry, rule._listOwnerPath, 1, validateNode );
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
                XMLElementPath::visit( entry, rule._listOwnerPath, 1, validateNode );
        }
        return bValid;
    }

    // 표는 코드가 이름으로 읽는다 — 배포 런타임의 카탈로그 읽기도 같은 검사를 하므로 엔진 팩에 담는다.
    SW_STATIC_REGISTRATION( AssetCookRoot, DataCatalogReferenceTable, DataCatalogReferenceRules::kTableAssetID );
} // namespace sw

#include "DataCatalogReferenceRules.cpp.gen.inl"
