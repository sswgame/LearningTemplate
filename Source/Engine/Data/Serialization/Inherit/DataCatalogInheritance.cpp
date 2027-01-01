#include "pch.h"

#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/Pack/AssetCookRoot.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 규칙 표의 줄(`<Catalog root>`)의 속성 스키마입니다. */
    REFLECT()
    struct DataInheritanceRuleRowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _root; ///< 규칙을 받는 문서의 루트 이름
    };

    /** @brief 규칙 표의 항목 종류 · 칸(`<Entry name key>` · `<Field name key>`)의 속성 스키마입니다. */
    REFLECT()
    struct DataInheritanceRuleFieldDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name; ///< 원소 이름
        PROPERTY()
        string _key; ///< 목록 원소의 열쇠 속성. `<Entry>` 는 꼭 적는다
    };

    namespace
    {
        struct DataCatalogInheritanceInternal
        {
            /**
             * @brief 파일 상속을 합치는 동안 항목의 `_base` 를 담아 두는 이름입니다.
             * @details 합치기는 `_base` 를 파일에만 있는 칸으로 보고 지운다. 항목의 부모는 파일을 다 합친 뒤에 찾아야 하므로(자식 파일이 부모 파일의 항목을 고치고, 부모로 삼는다) 그때까지 보통 칸으로 남긴다.
             */
            static constexpr const utf8* kEntryBaseTransit = "_entryBaseTransit";

            static constexpr const utf8* kCatalogElement = "Catalog"; ///< 규칙 표: 카탈로그 한 줄
            static constexpr const utf8* kEntryElement   = "Entry";   ///< 규칙 표: 카탈로그의 항목 종류(`key` 필수)
            static constexpr const utf8* kFieldElement   = "Field";   ///< 규칙 표: 칸(`key` 가 있으면 목록 원소의 열쇠). 카탈로그 줄 바로 아래면 항목이 아닌 칸이다(`_base` 를 받지 않는다)

            /** @brief 속성과 글을 옮깁니다. @p pRenameFrom 이름의 속성은 @p pRenameTo 로 적고, @p pRenameTo 가 nullptr 이면 뺍니다(@p pRenameFrom 이 nullptr 이면 그대로). */
            static void copyOwnValues( const XMLNode& sourceNode, const XMLNode& outValue, const utf8* pRenameFrom, const utf8* pRenameTo )
            {
                for ( XMLNode::Attribute attribute = sourceNode.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    const bool bRename = pRenameFrom != nullptr && attribute.isNamed( pRenameFrom );
                    if ( bRename && pRenameTo == nullptr )
                        continue;
                    outValue.setAttribute( bRename ? pRenameTo : attribute.getName(), attribute.getValue() );
                }
                if ( StringUtil::isNullOrEmpty( sourceNode.getText() ) == false )
                    outValue.setValue( sourceNode.getText() );
            }

            /**
             * @brief 같은 이름의 형제를 그 이름의 래퍼 하나로 묶습니다(구조체 칸은 그대로). 규칙에 없는 이름도 묶어 통째로 바뀌게 합니다.
             * @param bOwnBaseIsEntry 이 원소가 파일 상속 단계의 항목이면 true 입니다(`_base` 를 `kEntryBaseTransit` 로 옮긴다).
             * @param bItemsAreEntries 이 원소가 파일의 루트이면 true 입니다. 자식 목록의 원소가 항목입니다.
             */
            [[nodiscard]] static bool wrapElement( const XMLNode& sourceNode, const DataInheritanceSchema& schema, const XMLNode& outValue, bool bOwnBaseIsEntry, bool bItemsAreEntries, string_view sourceName )
            {
                copyOwnValues( sourceNode, outValue, bOwnBaseIsEntry ? AssetXMLFormat::kBaseAttribute : nullptr, bOwnBaseIsEntry ? kEntryBaseTransit : nullptr );
                vector<string> listSeen;
                for ( const XMLNode child : sourceNode.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    const string name{ child.getName() };
                    if ( VectorUtil::addUnique( listSeen, name ) == false )
                        continue;
                    const DataInheritanceSchema* pField = schema.findField( name );
                    if ( pField != nullptr && pField->_keyAttribute.empty() )
                    {
                        if ( child.findNextSibling( name.c_str() ).isValid() )
                        {
                            SW_LOG_ERROR_ID( "DataCatalogInheritance.FieldRepeated", "'%#': <%#> is written twice in <%#> - the inheritance rule says it is a single field", sourceName, name, sourceNode.getName() );
                            return false;
                        }
                        if ( wrapElement( child, *pField, outValue.appendChild( name.c_str() ), false, false, sourceName ) == false )
                            return false;
                        continue;
                    }
                    const XMLNode wrapper = outValue.appendChild( name.c_str() );
                    for ( const XMLNode item : sourceNode.children( name.c_str() ) ) // `child` 가 그 이름의 첫 원소라 첫 원소부터 훑는 것과 같다
                    {
                        if ( pField != nullptr )
                        {
                            if ( wrapElement( item, *pField, wrapper.appendChild( name.c_str() ), bItemsAreEntries, false, sourceName ) == false )
                                return false;
                        }
                        else if ( item.getAttributeText( DataInheritance::kOpAttribute ) != DataCatalogInheritance::kOpClear )
                        {
                            (void)wrapper.appendClone( item );
                        }
                    }
                }
                return true;
            }

            /** @brief `wrapElement` 를 되돌립니다. 합친 원소 아래의 작업 칸은 합치기가 이미 지웠습니다. */
            static void unwrapElement( const XMLNode& sourceNode, const DataInheritanceSchema& schema, const XMLNode& outValue )
            {
                copyOwnValues( sourceNode, outValue, kEntryBaseTransit, AssetXMLFormat::kBaseAttribute );
                unwrapChildren( sourceNode, schema, outValue );
            }

            static void unwrapChildren( const XMLNode& sourceNode, const DataInheritanceSchema& schema, const XMLNode& outValue )
            {
                for ( const XMLNode child : sourceNode.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    const DataInheritanceSchema* pField = schema.findField( child.getName() );
                    if ( pField != nullptr && pField->_keyAttribute.empty() )
                    {
                        unwrapElement( child, *pField, outValue.appendChild( child.getName() ) );
                        continue;
                    }
                    for ( const XMLNode item : child.children() )
                    {
                        if ( item.isElement() == false )
                            continue;
                        if ( pField != nullptr )
                            unwrapElement( item, *pField, outValue.appendChild( item.getName() ) );
                        else
                            (void)outValue.appendClone( item );
                    }
                }
            }

            [[nodiscard]] static bool wrapToText( const XMLNode& root, const DataInheritanceSchema& schema, bool bItemsAreEntries, string_view sourceName, string& outText )
            {
                XMLDocument   doc;
                const XMLNode out = doc.appendRoot( root.getName() );
                if ( wrapElement( root, schema, out, false, bItemsAreEntries, sourceName ) == false )
                    return false;
                outText = doc.saveToString();
                return true;
            }

            /** @brief 부모 파일을 래퍼 꼴의 글로 돌려줍니다(파일 상속 단계). */
            class WrappedFileSource final : public DataInheritanceSource
            {
            public:
                WrappedFileSource( const DataInheritanceSchema& schema, DataInheritanceSource& source )
                    : DataInheritanceSource{ source.findMaxDepth() }
                    , _schema{ schema }
                    , _source{ source }
                {
                }

                [[nodiscard]] bool readText( string_view assetID, string& outText ) override
                {
                    string      text;
                    XMLDocument doc;
                    if ( _source.readText( assetID, text ) == false || doc.parse( text, assetID ) == false )
                        return false;
                    return wrapToText( doc.getRoot(), _schema, true, assetID, outText );
                }

            private:
                const DataInheritanceSchema& _schema;
                DataInheritanceSource&       _source;
            };

            /** @brief 파일 상속을 펼쳐 @p outDoc 에 둡니다. 항목의 `_base` 는 그대로 남습니다. */
            [[nodiscard]] static bool flattenFile( string_view text, string_view sourceName, const DataInheritanceSchema& schema, DataInheritanceSource& source, XMLDocument& outDoc )
            {
                if ( outDoc.parse( text, sourceName ) == false )
                    return false;
                const XMLNode root = outDoc.getRoot();
                if ( root.getAttributeText( AssetXMLFormat::kBaseAttribute ).empty() )
                    return true;
                string wrappedText;
                if ( wrapToText( root, schema, true, sourceName, wrappedText ) == false )
                    return false;
                WrappedFileSource wrappedSource{ schema, source };
                string            mergedText;
                if ( DataInheritance::flatten( wrappedText, sourceName, schema, wrappedSource, mergedText ) == false )
                    return false;
                XMLDocument mergedDoc;
                if ( mergedDoc.parse( mergedText, sourceName ) == false )
                    return false;
                XMLDocument unwrappedDoc;
                unwrapElement( mergedDoc.getRoot(), schema, unwrappedDoc.appendRoot( mergedDoc.getRoot().getName() ) );
                outDoc = std::move( unwrappedDoc );
                return true;
            }

            /** @brief 항목의 부모로 읽은 다른 파일들입니다. 한 번의 펼치기 안에서 같은 파일을 다시 합치지 않습니다. */
            class ParentFiles
            {
            public:
                ParentFiles( const DataInheritanceSchema& schema, DataInheritanceSource& source )
                    : _schema{ schema }
                    , _source{ source }
                    , _listFile{}
                {
                }

                /** @brief 바깥 읽기가 실어 온 깊이 상한입니다(항목 상속도 같은 값을 쓴다). */
                [[nodiscard]] optional<uint32> findMaxDepth() const { return _source.findMaxDepth(); }

                /** @brief @p assetID 의 파일 상속을 펼친 루트입니다. 읽지 못하면 무효입니다. */
                XMLNode loadRoot( string_view assetID )
                {
                    for ( const LoadedFile& file : _listFile )
                    {
                        if ( string_view( file._assetID ) == assetID )
                            return file._doc.getRoot();
                    }
                    string     text;
                    LoadedFile file;
                    if ( _source.readText( assetID, text ) == false || flattenFile( text, assetID, _schema, _source, file._doc ) == false )
                        return {};
                    file._assetID = string{ assetID };
                    _listFile.push_back( std::move( file ) );
                    return _listFile.back()._doc.getRoot();
                }

            private:
                struct LoadedFile
                {
                    string      _assetID;
                    XMLDocument _doc;
                };

                const DataInheritanceSchema& _schema;
                DataInheritanceSource&       _source;
                vector<LoadedFile>           _listFile;
            };

            /** @brief 항목 하나의 부모를 `<id>` 또는 `<에셋 id>#<id>` 로 찾아 래퍼 꼴의 글로 돌려줍니다. */
            class EntrySource final : public DataInheritanceSource
            {
            public:
                EntrySource( const XMLNode& fileRoot, const utf8* pTypeName, const string& keyAttribute, const DataInheritanceSchema& entrySchema, ParentFiles& parentFiles )
                    : DataInheritanceSource{ parentFiles.findMaxDepth() }
                    , _fileRoot{ fileRoot }
                    , _pTypeName{ pTypeName }
                    , _keyAttribute{ keyAttribute }
                    , _entrySchema{ entrySchema }
                    , _parentFiles{ parentFiles }
                {
                }

                [[nodiscard]] bool readText( string_view baseID, string& outText ) override
                {
                    const size_t      separator  = baseID.find( DataCatalogInheritance::kFileSeparator );
                    const bool        bOtherFile = separator != string_view::npos;
                    const string_view filePart   = bOtherFile ? baseID.substr( 0, separator ) : string_view{};
                    const string_view entryPart  = bOtherFile ? baseID.substr( separator + 1 ) : baseID;
                    const XMLNode     root       = bOtherFile ? _parentFiles.loadRoot( filePart ) : _fileRoot;
                    if ( root.isValid() == false )
                        return false;
                    XMLNode entry{};
                    for ( const XMLNode candidate : root.children( _pTypeName ) )
                    {
                        if ( candidate.getAttributeText( _keyAttribute.c_str() ) == entryPart )
                        {
                            entry = candidate;
                            break;
                        }
                    }
                    if ( entry.isValid() == false )
                        return false;
                    XMLDocument   doc;
                    const XMLNode out = doc.appendRoot( _pTypeName );
                    if ( wrapElement( entry, _entrySchema, out, false, false, baseID ) == false )
                        return false;
                    // 다른 파일 항목의 `_base` 는 그 파일 기준이다 — 이 문서에서 찾지 않게 파일을 붙인다.
                    const string_view grandParent      = out.getAttributeText( AssetXMLFormat::kBaseAttribute );
                    const bool        bBaseWithoutFile = grandParent.empty() == false && grandParent.find( DataCatalogInheritance::kFileSeparator ) == string_view::npos;
                    if ( bOtherFile && bBaseWithoutFile )
                    {
                        string qualified{ filePart };
                        qualified += DataCatalogInheritance::kFileSeparator;
                        qualified += grandParent;
                        out.setAttribute( AssetXMLFormat::kBaseAttribute, string_view( qualified ) );
                    }
                    outText = doc.saveToString();
                    return true;
                }

            private:
                XMLNode                      _fileRoot;
                const utf8*                  _pTypeName;
                const string&                _keyAttribute;
                const DataInheritanceSchema& _entrySchema;
                ParentFiles&                 _parentFiles;
            };

            /** @brief 항목 하나를 펼쳐 @p outRoot 의 자식으로 더합니다. */
            [[nodiscard]] static bool flattenEntry( const XMLNode& entry, const XMLNode& fileRoot, const DataInheritanceSchema& schema, ParentFiles& parentFiles, string_view sourceName, const XMLNode& outRoot )
            {
                const DataInheritanceSchema* pType = schema.findField( entry.getName() );
                if ( pType == nullptr || pType->_keyAttribute.empty() )
                {
                    SW_LOG_ERROR_ID( "DataCatalogInheritance.TypeNotListed", "'%#': <%#> has %# or %# but it is not an entry type of <%#> in %#", sourceName, entry.getName(), AssetXMLFormat::kBaseAttribute,
                                     DataCatalogInheritance::kAbstractAttribute, fileRoot.getName(), DataCatalogInheritance::kTableAssetID );
                    return false;
                }
                DataInheritanceSchema entrySchema = *pType; // 항목 문서의 맨 위는 목록이 아니라 칸이다
                entrySchema._keyAttribute.clear();
                string entryName{ sourceName };
                entryName += DataCatalogInheritance::kFileSeparator;
                entryName += entry.getAttributeText( pType->_keyAttribute.c_str() );

                string wrappedText;
                if ( wrapToText( entry, entrySchema, false, entryName, wrappedText ) == false )
                    return false;
                EntrySource entrySource{ fileRoot, entry.getName(), pType->_keyAttribute, entrySchema, parentFiles };
                string      mergedText;
                if ( DataInheritance::flatten( wrappedText, entryName, entrySchema, entrySource, mergedText ) == false )
                    return false;
                XMLDocument mergedDoc;
                if ( mergedDoc.parse( mergedText, entryName ) == false )
                    return false;
                // 틀 표시는 부모에게서 온 것도 자기 것도 여기서 빠진다 — 자식은 틀이 되지 않는다.
                const XMLNode outEntry = outRoot.appendChild( entry.getName() );
                copyOwnValues( mergedDoc.getRoot(), outEntry, DataCatalogInheritance::kAbstractAttribute, nullptr );
                unwrapChildren( mergedDoc.getRoot(), entrySchema, outEntry );
                return true;
            }

            /** @brief `flatten` · `flattenForEditing` 의 몸통입니다. @p bKeepAbstract 이면 틀 항목도 남깁니다. */
            [[nodiscard]] static bool flattenDocument( string_view text, string_view sourceName, const DataInheritanceSchema& schema, DataInheritanceSource& source, bool bKeepAbstract, string& outText )
            {
                XMLDocument fileDoc;
                if ( flattenFile( text, sourceName, schema, source, fileDoc ) == false )
                    return false;
                const XMLNode fileRoot = fileDoc.getRoot();
                XMLDocument   outDoc;
                const XMLNode outRoot = outDoc.appendRoot( fileRoot.getName() );
                copyOwnValues( fileRoot, outRoot, AssetXMLFormat::kBaseAttribute, nullptr );
                XMLDocument   droppedDoc; // 틀도 펼쳐 본다 — 깨진 부모 · 규칙에 없는 종류가 자식이 생길 때까지 숨지 않는다
                const XMLNode droppedRoot = droppedDoc.appendRoot( fileRoot.getName() );
                ParentFiles   parentFiles{ schema, source };
                for ( const XMLNode entry : fileRoot.children() )
                {
                    if ( entry.isElement() == false )
                        continue;
                    const bool bAbstract = entry.hasAttribute( DataCatalogInheritance::kAbstractAttribute );
                    if ( bAbstract && entry.getAttributeText( DataCatalogInheritance::kAbstractAttribute ) != "true" )
                    {
                        SW_LOG_ERROR_ID( "DataCatalogInheritance.AbstractInvalid", "'%#': <%#> 의 %#=\"%#\" 는 받지 않는다 - 틀이면 \"true\", 아니면 칸을 지운다", sourceName, entry.getName(),
                                         DataCatalogInheritance::kAbstractAttribute, entry.getAttributeText( DataCatalogInheritance::kAbstractAttribute ) );
                        return false;
                    }
                    if ( bAbstract == false && entry.hasAttribute( AssetXMLFormat::kBaseAttribute ) == false )
                        (void)outRoot.appendClone( entry );
                    else if ( flattenEntry( entry, fileRoot, schema, parentFiles, sourceName, bAbstract && bKeepAbstract == false ? droppedRoot : outRoot ) == false )
                        return false;
                }
                outText = outDoc.saveToString();
                return true;
            }

            /** @brief `<Entry>` · `<Field>` 가 받는 자식 원소 이름이면 true 입니다(안의 칸은 `readSchemaProperties` 가 이어 읽는다). */
            static bool isRuleChildName( const utf8* pName ) { return XMLNode::isSameName( pName, kFieldElement ); }

            /** @brief 규칙 표의 줄 하나(@p node)의 @p pChildName 자식을 @p outValue 의 칸으로 읽습니다. */
            [[nodiscard]] static bool readSchemaProperties( const XMLNode& node, const utf8* pChildName, DataInheritanceSchema& outValue, bool bKeyRequired )
            {
                bool bValid = true;
                for ( const XMLNode element : node.children( pChildName ) )
                {
                    auto [def, bRead]      = XMLFields::readPropertiesAndReport<DataInheritanceRuleFieldDef>( element, DataCatalogInheritance::kTableAssetID, nullptr, &isRuleChildName );
                    const bool bKeyMissing = bKeyRequired && def._key.empty();
                    const bool bNameless   = bRead == false || def._name.empty();
                    if ( bNameless || bKeyMissing )
                    {
                        SW_LOG_ERROR_ID( "DataCatalogInheritance.RuleInvalid", "%#: a rule of <%#> has no name or no key", DataCatalogInheritance::kTableAssetID, outValue._name );
                        bValid = false;
                        continue;
                    }
                    DataInheritanceSchema field{ def._name };
                    field._keyAttribute = std::move( def._key );
                    bValid              = readSchemaProperties( element, kFieldElement, field, false ) && bValid;
                    outValue._listChild.push_back( std::move( field ) );
                }
                return bValid;
            }

            /** @brief 표 글에서 루트가 @p rootName 인 카탈로그 줄을 규칙으로 읽습니다. */
            [[nodiscard]] static bool readRow( string_view tableText, string_view rootName, DataInheritanceSchema& outSchema, bool& outbListed )
            {
                outbListed = false;
                XMLDocument doc;
                if ( doc.parse( tableText, DataCatalogInheritance::kTableAssetID ) == false )
                {
                    SW_LOG_ERROR_ID( "DataCatalogInheritance.TableInvalid", "Inheritance rule table '%#' could not be parsed: %#", DataCatalogInheritance::kTableAssetID, doc.getLastError() );
                    return false;
                }
                const DataInheritanceRuleRowDef shape{};
                for ( const XMLNode row : doc.getRoot().children( kCatalogElement ) )
                {
                    const utf8* const pRowRoot = XMLFields::findFieldText( row, shape, shape._root ); // 줄 찾기다 — 문서를 읽을 때마다 표를 훑으므로 맞는 줄의 칸만 푼다
                    if ( pRowRoot == nullptr || hashed_string::matchesWrittenName( rootName, pRowRoot ) == false )
                        continue;
                    DataInheritanceSchema schema{ rootName };
                    if ( readSchemaProperties( row, kEntryElement, schema, true ) == false )
                        return false;
                    // 카탈로그 줄의 `<Field>` 는 항목 종류가 아닌 루트 칸이다 — 래퍼 하나에 든 열쇠 목록(입력 맵의 `<layers><layer name>`)처럼 항목 id 가 없는 것.
                    if ( readSchemaProperties( row, kFieldElement, schema, false ) == false )
                        return false;
                    outSchema  = std::move( schema );
                    outbListed = true;
                    return true;
                }
                return true;
            }
        };
    } // namespace

    bool DataCatalogInheritance::isInheritanceMentioned( string_view text )
    {
        return text.find( AssetXMLFormat::kBaseAttribute ) != string_view::npos || text.find( kAbstractAttribute ) != string_view::npos;
    }

    bool DataCatalogInheritance::loadRule( string_view rootName, DataInheritanceSchema& outSchema, bool& outbListed )
    {
        outbListed = false;
        // 표는 에셋이다 — 쿠킹 작업 안이면 그 작업의 입력이 되고, 배포 구성은 엔진 팩에서 읽는다.
        string text;
        return AssetIO::readTextAssetOrLog( AssetID{ kTableAssetID }, "카탈로그 상속 규칙 표", text ) &&
               DataCatalogInheritanceInternal::readRow( text, rootName, outSchema, outbListed );
    }

    bool DataCatalogInheritance::flatten( string_view text, string_view sourceName, const DataInheritanceSchema& schema, DataInheritanceSource& source, string& outText )
    {
        return DataCatalogInheritanceInternal::flattenDocument( text, sourceName, schema, source, false, outText );
    }

    bool DataCatalogInheritance::flattenForEditing( string_view text, string_view sourceName, const DataInheritanceSchema& schema, DataInheritanceSource& source, string& outText )
    {
        return DataCatalogInheritanceInternal::flattenDocument( text, sourceName, schema, source, true, outText );
    }

    bool DataCatalogInheritance::tryMakeFileDelta( string_view fullText, string_view parentFullText, const DataInheritanceSchema& schema, string_view baseID, string& outText )
    {
        using Internal = DataCatalogInheritanceInternal;
        XMLDocument fullDoc;
        XMLDocument parentDoc;
        if ( fullDoc.parse( fullText, "delta" ) == false || parentDoc.parse( parentFullText, baseID ) == false )
        {
            SW_LOG_ERROR_ID( "DataCatalogInheritance.DeltaNotXML", "A catalog delta of base '%#' could not be made - one side is not XML", baseID );
            return false;
        }
        string wrappedFull;
        string wrappedParent;
        if ( Internal::wrapToText( fullDoc.getRoot(), schema, true, "delta", wrappedFull ) == false || Internal::wrapToText( parentDoc.getRoot(), schema, true, baseID, wrappedParent ) == false )
            return false;
        string      wrappedDelta;
        XMLDocument deltaDoc;
        if ( DataInheritance::tryMakeDelta( wrappedFull, wrappedParent, schema, baseID, wrappedDelta ) == false || deltaDoc.parse( wrappedDelta, baseID ) == false )
            return false;
        XMLDocument outDoc;
        Internal::unwrapElement( deltaDoc.getRoot(), schema, outDoc.appendRoot( deltaDoc.getRoot().getName() ) );
        outText = outDoc.saveToString();
        return true;
    }

    bool DataCatalogInheritance::flattenIfListed( string_view text, string_view sourceName, DataInheritanceSource& source, bool& outbFlattened, string& outText )
    {
        outbFlattened = false;
        if ( isInheritanceMentioned( text ) == false )
            return true; // 거의 모든 파일이 여기서 끝난다 — 런타임 읽기 · 팩 쿠커가 모든 파일을 지나 보내는 자리다
        if ( DataInheritance::isLikelyXMLText( text ) == false )
            return true;
        XMLDocument doc;
        if ( doc.parse( text, sourceName ) == false )
            return true; // 깨진 글은 읽는 쪽이 자기 오류로 알린다
        const XMLNode root     = doc.getRoot();
        bool          bInherit = root.hasAttribute( AssetXMLFormat::kBaseAttribute );
        for ( const XMLNode child : root.children() )
        {
            bInherit = bInherit || child.hasAttribute( AssetXMLFormat::kBaseAttribute ) || child.hasAttribute( kAbstractAttribute );
        }
        if ( bInherit == false )
            return true;
        DataInheritanceSchema schema{ root.getName() };
        bool                  bListed = false;
        if ( loadRule( root.getName(), schema, bListed ) == false )
            return false;
        if ( bListed == false )
            return true; // 파이프라인 · 머티리얼 · 프리팹은 자기 입구가 펼친다
        outbFlattened = true;
        return flatten( text, sourceName, schema, source, outText );
    }

    // 표는 코드가 이름으로 읽는다 — 배포 런타임이 덮어쓰기 층을 얹을 때 읽으므로 엔진 팩에 담는다.
    SW_STATIC_REGISTRATION( AssetCookRoot, DataCatalogInheritanceTable, DataCatalogInheritance::kTableAssetID );
} // namespace sw

#include "DataCatalogInheritance.cpp.gen.inl"
