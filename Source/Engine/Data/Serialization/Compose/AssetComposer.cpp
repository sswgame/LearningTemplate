#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetComposer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/XML/XMLBinary.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief 문맥 종류 하나가 부모를 합치고 층을 얹는 법입니다. */
    struct AssetComposer::ParentRule
    {
        bool ( *_pComposeParents )( string_view text, string_view id, const AssetComposer& context, string& outText, bool& outbComposed );
        /** @brief 층 파일(부모를 적었다)을 @p source 의 부모 위에 얹습니다. 규칙은 읽는 쪽의 형식에서 옵니다. */
        bool ( *_pFlattenLayer )( string_view layerText, string_view layerID, const AssetComposer& context, DataInheritanceSource& source, string& outText );
        bool _bPackCook; ///< 팩 쿠킹 문맥이다 — 쿠킹 축 조건만 풀고 층을 얹지 않는다
    };

    namespace
    {
        /** @brief 층 파일의 부모(@p baseID)는 지금까지 합친 글로 답하고, 나머지 부모(다른 파일의 카탈로그 항목)는 에셋으로 읽습니다. */
        class AssetLayerBaseSource final : public DataInheritanceSource
        {
        public:
            AssetLayerBaseSource( string_view baseID, string_view baseText )
                : DataInheritanceSource{ engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth() }
                , _baseID{ baseID }
                , _baseText{ baseText }
            {
            }

            [[nodiscard]] bool readText( string_view assetID, string& outText ) override
            {
                if ( assetID == _baseID )
                {
                    outText = _baseText;
                    return true;
                }
                string text;
                if ( XMLReadUtil::readText( AssetID{ assetID }, text ) == false )
                    return false;
                // 배포본의 부모 파일은 펼친 글이라 틀(`_abstract`)이 없다. 개발 실행도 펼친 글로 답해야 틀을 부모로 쓴 층이 배포본에서야 깨지지 않는다.
                DataInheritanceAssetSource parentSource;
                bool                       bFlattened = false;
                if ( DataCatalogInheritance::flattenIfListed( text, assetID, parentSource, bFlattened, outText ) == false )
                    return false;
                if ( bFlattened == false )
                    outText = std::move( text );
                return true;
            }

        private:
            string _baseID;
            string _baseText;
        };

        struct AssetComposerInternal
        {
            /** @brief 원소 하나의 조건을 푼 결과입니다. */
            struct Decision
            {
                vector<pair<string, string>> _listOverride; ///< 참인 조건이 바꾼 (속성 이름, 값). 나중 조건이 이긴다
                vector<XMLNode>              _listKept;     ///< 남긴 조건 원소(적힌 차례)
                uint8                        _bRemoved : 1; ///< 참인 조건이 원소를 뺐다

                Decision()
                    : _listOverride{}
                    , _listKept{}
                    , _bRemoved{ SW_FALSE }
                {
                }
            };

            static void setOverride( Decision& inoutDecision, const utf8* pName, const utf8* pValue )
            {
                pair<string, string>* pFound = VectorUtil::findIf( inoutDecision._listOverride, [pName]( const pair<string, string>& entry )
                { return entry.first == pName; } );
                if ( pFound != nullptr )
                    pFound->second = pValue;
                else
                    inoutDecision._listOverride.emplace_back( pName, pValue );
            }

            /** @brief @p element 의 조건 원소를 차례로 풉니다. 틀린 조건 원소는 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool tryResolveElementConditions( const XMLNode& element, string_view id, AssetTagTiming resolvedTiming, const AssetTagSet& tags, Decision& outDecision, bool& inoutbChanged,
                                                                   vector<string>& inoutListLoadTag )
            {
                bool bKeepRest = false; // 이 원소에서 남긴 조건 뒤의 조건은 차례를 지키려 함께 남긴다
                for ( const XMLNode when : element.children( DataInheritance::kWhenElement ) )
                {
                    for ( const XMLNode child : when.children() )
                    {
                        if ( child.isElement() )
                        {
                            SW_LOG_ERROR_ID( "AssetCondition.WhenHasChildren", "'%#': <%#> in <%#> has a child <%#> - a condition sets attributes of the element it is in; put it inside the element it changes",
                                             id, DataInheritance::kWhenElement, element.getName(), child.getName() );
                            return false;
                        }
                    }
                    AssetTags::TagTest test;
                    if ( AssetTags::readTest( when, element, id, test ) == false )
                        return false;
                    const string_view op      = when.getAttributeText( DataInheritance::kOpAttribute );
                    const bool        bRemove = op == DataInheritance::kOpRemove;
                    if ( op.empty() == false && bRemove == false )
                    {
                        SW_LOG_ERROR_ID( "AssetCondition.UnknownOp", "'%#': <%#> in <%#> has %#='%#' - only %# is allowed", id, DataInheritance::kWhenElement, element.getName(),
                                         DataInheritance::kOpAttribute, op, DataInheritance::kOpRemove );
                        return false;
                    }
                    bool bSetsValue = false;
                    for ( XMLNode::Attribute attribute = when.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                    {
                        bSetsValue = bSetsValue || DataInheritance::isConditionAttribute( attribute.getName() ) == false;
                    }
                    if ( bSetsValue == false && bRemove == false )
                    {
                        SW_LOG_ERROR_ID( "AssetCondition.DoesNothing", "'%#': <%#> in <%#> neither sets a value nor removes the element", id, DataInheritance::kWhenElement, element.getName() );
                        return false;
                    }
                    for ( const string& tag : test._listLoadTag )
                    {
                        VectorUtil::addUnique( inoutListLoadTag, tag );
                    }
                    const bool bKeep = resolvedTiming == AssetTagTiming::Cook && ( bKeepRest || test._timing == AssetTagTiming::Load );
                    if ( bKeep )
                    {
                        bKeepRest = true;
                        outDecision._listKept.push_back( when );
                        continue;
                    }
                    inoutbChanged = true; // 푼 조건 원소는 결과에서 빠진다
                    if ( test.evaluate( tags ) == false )
                        continue;
                    if ( bRemove )
                        outDecision._bRemoved = SW_TRUE;
                    for ( XMLNode::Attribute attribute = when.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                    {
                        if ( DataInheritance::isConditionAttribute( attribute.getName() ) == false )
                            setOverride( outDecision, attribute.getName(), attribute.getValue() );
                    }
                }
                return true;
            }

            /** @brief @p sourceNode 의 속성 · 글 · 남긴 조건 · 자식(푼 것)을 @p outValue 에 씁니다. 자식이 빠지면 쓰지 않습니다. */
            [[nodiscard]] static bool writeResolved( const XMLNode& sourceNode, const Decision& decision, const XMLNode& outValue, string_view id, AssetTagTiming resolvedTiming, const AssetTagSet& tags,
                                                     bool& inoutbChanged, vector<string>& inoutListLoadTag )
            {
                for ( XMLNode::Attribute attribute = sourceNode.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    outValue.setAttribute( attribute.getName(), attribute.getValue() );
                }
                for ( const pair<string, string>& entry : decision._listOverride )
                {
                    outValue.setAttribute( entry.first.c_str(), string_view( entry.second ) );
                }
                if ( StringUtil::isNullOrEmpty( sourceNode.getText() ) == false )
                    outValue.setValue( sourceNode.getText() );
                for ( const XMLNode& kept : decision._listKept )
                {
                    (void)outValue.appendClone( kept );
                }
                for ( const XMLNode child : sourceNode.children() )
                {
                    if ( child.isElement() == false || DataInheritance::isWhenElement( child ) )
                        continue;
                    Decision childDecision;
                    if ( tryResolveElementConditions( child, id, resolvedTiming, tags, childDecision, inoutbChanged, inoutListLoadTag ) == false )
                        return false;
                    if ( childDecision._bRemoved == SW_TRUE )
                        continue;
                    if ( writeResolved( child, childDecision, outValue.appendChild( child.getName() ), id, resolvedTiming, tags, inoutbChanged, inoutListLoadTag ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 루트 이름 @p rootName 의 문서 규칙을 찾아 펼칩니다. 코드에 등록한 합치기(손 XML 형식) → 선언에서 만든 리플렉션 형식 규칙 차례입니다. 규칙 고르기는 이 한 곳이다.
             * @param outbFound 규칙이 있었으면 true 입니다. false 면 규칙이 없고, 알림은 부르는 쪽이 문맥에 맞게 남긴다.
             */
            [[nodiscard]] static bool flattenByRule( string_view text, string_view id, string_view rootName, DataInheritanceSource& source, string& outText, bool& outbFound )
            {
                outbFound = true;
                // 등록부는 대소문자를 무시해 찾는다. 뒤 조건은 늘 참이고, 철자가 갈렸으면 다른 이름 비교처럼 경고를 남긴다.
                const DataInheritanceSchemaEntry* pEntry = DataInheritanceSchemaRegistry::find( rootName );
                if ( pEntry != nullptr && hashed_string::matchesWrittenName( rootName, pEntry->_pRootName ) )
                    return pEntry->_pfnMerge != nullptr ? pEntry->_pfnMerge( text, id, source, outText ) : DataInheritance::flatten( text, id, pEntry->_pfnMakeSchema(), source, outText );
                const optional<DataInheritanceSchema> schema = DataInheritanceSchema::findDeclared( rootName );
                if ( schema.has_value() )
                    return DataInheritance::flatten( text, id, *schema, source, outText );
                outbFound = false;
                return false;
            }

            /** @brief 쿠킹본만 읽는 구성에서 `_base` 가 남아 있으면 오류를 남기고 false 입니다 — 런타임은 펼친 결과만 읽는다(`PackCooker`). */
            [[nodiscard]] static bool validateRuntimeFlatten( string_view id )
            {
                if ( AssetIO::usesSource() )
                    return true;
                SW_LOG_ERROR_ID( "DataInheritance.NotFlattened", "'%#' still has %# in cooked content - the pack cook flattens it (PackCooker)", id, AssetXMLFormat::kBaseAttribute );
                return false;
            }

            /** @brief 읽는 쪽이 아는 규칙으로 펼칩니다. */
            [[nodiscard]] static bool flattenFromAssets( string_view text, string_view id, const DataInheritanceSchema& schema, string& outText )
            {
                if ( validateRuntimeFlatten( id ) == false )
                    return false;
                DataInheritanceAssetSource source;
                return DataInheritance::flatten( text, id, schema, source, outText );
            }

            /**
             * @brief 루트 이름으로 규칙을 찾아 펼칩니다(`flattenByRule`). 규칙이 없으면 오류입니다.
             * @details 리플렉션 형식의 규칙은 선언에서 만든 표다 — 쿠커는 대상마다 올리는 모듈(서버는 Server 대상만)과 지어진 형식(서버는 Renderer 를 짓지 않는다)이 다르다.
             */
            [[nodiscard]] static bool flattenByRootName( string_view text, string_view id, DataInheritanceSource& source, string& outText, bool& outbComposed )
            {
                XMLDocument doc;
                if ( doc.parse( text, id ) == false )
                {
                    SW_LOG_ERROR_ID( "DataInheritance.NotXML2", "'%#' could not be parsed: %#", id, doc.getLastError() );
                    return false;
                }
                const string_view rootName = doc.getRoot().getName();
                bool              bFound   = false;
                const bool        bMerged  = flattenByRule( text, id, rootName, source, outText, bFound );
                outbComposed               = true;
                if ( bFound )
                    return bMerged;
                SW_LOG_ERROR_ID( "DataInheritance.NoSchema", "'%#': <%#> has %# but no merge rule the cook can see - the root is neither a reflected type nor a registered format (SW_DATA_INHERITANCE_SCHEMA)",
                                 id, rootName, AssetXMLFormat::kBaseAttribute );
                return false;
            }

            // ------------------------------------------------------------------------------
            // 문맥별 부모 단계와 층 얹기 — `getParentRuleOps` 의 표가 고른다.
            // ------------------------------------------------------------------------------

            [[nodiscard]] static bool composeByCatalogTable( string_view text, string_view id, const AssetComposer& /*context*/, string& outText, bool& outbComposed )
            {
                // 쿠킹본만 읽는 구성은 펼친 결과만 있으므로 보지 않는다(남은 `_base` 는 읽기의 모르는 칸 오류다).
                if ( DataCatalogInheritance::isInheritanceMentioned( text ) == false || AssetIO::usesSource() == false )
                    return true;
                DataInheritanceAssetSource source;
                return DataCatalogInheritance::flattenIfListed( text, id, source, outbComposed, outText );
            }

            [[nodiscard]] static bool composeBySchema( string_view text, string_view id, const AssetComposer& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                return flattenFromAssets( text, id, context._pfnMakeSchema(), outText );
            }

            [[nodiscard]] static bool composeByType( string_view text, string_view id, const AssetComposer& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                // 쿠커와 같은 규칙을 쓴다(선언에서 만든 표). 표에 없으면 개발 실행도 쿠킹처럼 멈춰야 쿠킹에서야 드러나지 않는다.
                if ( validateRuntimeFlatten( id ) == false )
                    return false;
                const utf8*                pRootName = context._pTypeInfo->_name.c_str();
                DataInheritanceAssetSource source;
                bool                       bFound  = false;
                const bool                 bMerged = flattenByRule( text, id, pRootName, source, outText, bFound );
                if ( bFound )
                    return bMerged;
                SW_LOG_ERROR_ID( "DataInheritance.NoSchema", "'%#': <%#> has %# but the cook has no merge rule for this type - it could not flatten it either", id, pRootName,
                                 AssetXMLFormat::kBaseAttribute );
                return false;
            }

            [[nodiscard]] static bool composeByMerge( string_view text, string_view id, const AssetComposer& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                if ( validateRuntimeFlatten( id ) == false )
                    return false;
                DataInheritanceAssetSource source;
                return context._pfnMerge( text, id, source, outText );
            }

            [[nodiscard]] static bool composeByRootName( string_view text, string_view id, const AssetComposer& context, string& outText, bool& outbComposed )
            {
                if ( DataCatalogInheritance::flattenIfListed( text, id, *context._pSource, outbComposed, outText ) == false )
                    return false;
                if ( outbComposed || DataInheritance::findBasePath( text ).empty() )
                    return true;
                return flattenByRootName( text, id, *context._pSource, outText, outbComposed );
            }

            [[nodiscard]] static bool layerBySchema( string_view layerText, string_view layerID, const AssetComposer& context, DataInheritanceSource& source, string& outText )
            {
                return DataInheritance::flatten( layerText, layerID, context._pfnMakeSchema(), source, outText );
            }

            [[nodiscard]] static bool layerByType( string_view layerText, string_view layerID, const AssetComposer& context, DataInheritanceSource& source, string& outText )
            {
                return DataInheritance::flatten( layerText, layerID, DataInheritanceSchema::makeFromType( *context._pTypeInfo ), source, outText );
            }

            [[nodiscard]] static bool layerByMerge( string_view layerText, string_view layerID, const AssetComposer& context, DataInheritanceSource& source, string& outText )
            {
                return context._pfnMerge( layerText, layerID, source, outText );
            }

            [[nodiscard]] static bool layerByCatalogTable( string_view layerText, string_view layerID, const AssetComposer& /*context*/, DataInheritanceSource& source,
                                                           string& outText )
            {
                XMLDocument doc;
                if ( doc.parse( layerText, layerID ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetLayer.NotXML", "Asset layer '%#' could not be parsed: %#", layerID, doc.getLastError() );
                    return false;
                }
                const string_view     rootName = doc.getRoot().getName();
                DataInheritanceSchema catalogSchema{ rootName };
                bool                  bListed = false;
                if ( DataCatalogInheritance::loadRule( rootName, catalogSchema, bListed ) == false )
                    return false;
                if ( bListed )
                    return DataCatalogInheritance::flatten( layerText, layerID, catalogSchema, source, outText );
                bool       bFound  = false;
                const bool bMerged = flattenByRule( layerText, layerID, rootName, source, outText, bFound );
                if ( bFound )
                    return bMerged;
                SW_LOG_ERROR_ID( "AssetLayer.NoRule", "Asset layer '%#': <%#> has no merge rule - add it to %# or read it through its own reader", layerID, rootName,
                                 DataCatalogInheritance::kTableAssetID );
                return false;
            }

            /** @brief 팩 쿠킹은 층을 얹지 않는다 — 층은 읽을 때 합친다. */
            [[nodiscard]] static bool layerInPackCook( string_view /*layerText*/, string_view layerID, const AssetComposer& /*context*/, DataInheritanceSource& /*source*/,
                                                       string& /*outText*/ )
            {
                SW_LOG_ERROR_ID( "AssetLayer.CookContext", "Asset layer '%#' reached the pack cook - layers are composed at load", layerID );
                return false;
            }

            // 문맥마다의 줄이다. 리플렉션 형식의 층은 리플렉션에서 규칙을 만든다(코드가 곁에 있으니 표를 읽지 않는다). 선언에서 만든 표와 리플렉션이 같은지는
            // `AssetComposerTest.DeclaredRulesMatchReflection` 이 본다. 카탈로그 표 문맥은 표를 읽는다 — 표는 엔진 팩에 담겨 배포 런타임의 층(DLC · 모드)도 읽는다.
            static constexpr AssetComposer::ParentRule kCatalogTable{ &composeByCatalogTable, &layerByCatalogTable, false }; ///< 카탈로그 표에 있는 루트만 펼친다. 나머지 `_base` 는 읽는 쪽 몫이다(`DataDocumentUtil::parseData`)
            static constexpr AssetComposer::ParentRule kKnownSchema{ &composeBySchema, &layerBySchema, false };              ///< 읽는 쪽이 아는 손 규칙으로 펼친다
            static constexpr AssetComposer::ParentRule kKnownType{ &composeByType, &layerByType, false };                    ///< 읽는 쪽이 아는 리플렉션 형식으로 펼친다
            static constexpr AssetComposer::ParentRule kKnownMerge{ &composeByMerge, &layerByMerge, false };                 ///< 읽는 쪽이 아는 합치기 함수로 펼친다(칸 규칙으로 풀리지 않는 형식)
            static constexpr AssetComposer::ParentRule kRootName{ &composeByRootName, &layerInPackCook, true };              ///< 루트 이름으로 규칙을 찾아 펼친다(팩 쿠커)

            /** @brief 에셋 id 로 읽는 문맥에 얹을 층 파일이 하나라도 있으면 true 입니다. */
            [[nodiscard]] static bool hasLayer( const AssetComposer& context )
            {
                if ( context._assetID.isEmpty() )
                    return false;
                return ContainerUtil::containsIf( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers(), [&context]( const string& root )
                { return AssetIO::hasAsset( AssetID{ AssetComposition::makeLayerAssetID( root, context._assetID.view() ) } ); } );
            }

            /**
             * @brief 덮어쓰기 층 단계입니다. 층마다 `<뿌리>/<id>` 가 있으면 그 파일의 조건을 풀고 지금까지 합친 글을 부모로 얹습니다.
             * @return 층 파일의 부모(`_base`)가 없거나 그 에셋이 아니거나, 합치지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool composeLayers( const AssetComposer& context, const AssetTagSet& tags, string& inoutText, bool& outbLayered, vector<string>& inoutListLoadTag )
            {
                const string_view assetID = context._assetID.view();
                for ( const string& root : engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() )
                {
                    const AssetID layerID{ AssetComposition::makeLayerAssetID( root, assetID ) };
                    if ( AssetIO::hasAsset( layerID ) == false )
                        continue;
                    string layerText;
                    if ( XMLReadUtil::readText( layerID, layerText ) == false )
                    {
                        SW_LOG_ERROR_ID( "AssetLayer.NotRead", "Asset layer '%#' could not be read", layerID.view() );
                        return false;
                    }
                    // 층의 조건은 층의 차이에 얹는다 — 거짓이면 그 차이를 얹지 않는다.
                    string resolvedText;
                    bool   bResolved = false;
                    if ( AssetComposer::tryResolveConditions( layerText, layerID.view(), AssetTagTiming::Load, tags, resolvedText, bResolved, inoutListLoadTag ) == false )
                        return false;
                    if ( context.mergeLayer( bResolved ? string_view( resolvedText ) : string_view( layerText ), layerID.view(), assetID, inoutText ) == false )
                        return false;
                    outbLayered = true;
                }
                return true;
            }
        };
    } // namespace

    AssetComposer AssetComposer::withAsset( const AssetID& assetID ) const
    {
        SW_ASSERT( _pParentRule->_bPackCook == false && "the pack cook reads files, not resources - layers are composed at load" );
        AssetComposer context = *this;
        context._assetID      = assetID;
        return context;
    }

    AssetComposer AssetComposer::withTagOverride( const AssetTagSet& overrideTags ) const
    {
        SW_ASSERT( _pParentRule->_bPackCook == false && "the pack cook resolves cook axes only - a preview context never reaches it" );
        AssetComposer context = *this;
        context._pTagOverride = overrideTags.getTags().empty() ? nullptr : &overrideTags;
        return context;
    }

    AssetComposer AssetComposer::forDocument()
    {
        return AssetComposer{ &AssetComposerInternal::kCatalogTable, nullptr, nullptr, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposer AssetComposer::forSchema( DataInheritance::MakeSchemaFunction pfnMakeSchema )
    {
        return AssetComposer{ &AssetComposerInternal::kKnownSchema, pfnMakeSchema, nullptr, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposer AssetComposer::forType( const TypeInfo& typeInfo )
    {
        return AssetComposer{ &AssetComposerInternal::kKnownType, nullptr, &typeInfo, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposer AssetComposer::forMerge( DataInheritance::MergeFunction pfnMerge )
    {
        return AssetComposer{ &AssetComposerInternal::kKnownMerge, nullptr, nullptr, pfnMerge, nullptr, AssetID{}, nullptr };
    }

    AssetComposer AssetComposer::forPackCook( DataInheritanceSource& source )
    {
        return AssetComposer{ &AssetComposerInternal::kRootName, nullptr, nullptr, nullptr, &source, AssetID{}, nullptr };
    }

    bool AssetComposer::compose( string_view text, string_view id, string& outText, bool& outbComposed ) const
    {
        outbComposed = false;
        // 태그 · 층을 보기 전에 세대를 잡는다. 기록할 때까지 온 변경 알림은 기록이 알아채 이 에셋을 다시 읽는다.
        const optional<AssetComposition::ReadGeneration> readGeneration = _assetID.isEmpty() ? nullopt : optional<AssetComposition::ReadGeneration>{ engine::EngineScopeUtil::getSubsystem<AssetComposition>().beginRead() };
        if ( XMLBinary::isBinary( text ) )
        {
            // 이진 쿠킹본이다 — 부모 · 조건은 쿠커가 이미 풀었다. 얹을 층이 있을 때만 글로 되살려 같은 길을 지난다.
            if ( AssetComposerInternal::hasLayer( *this ) == false )
            {
                if ( readGeneration.has_value() && _pTagOverride == nullptr )
                    engine::EngineScopeUtil::getSubsystem<AssetComposition>().record( *readGeneration, _assetID.view(), {}, false, text );
                return true;
            }
            string decodedText;
            if ( XMLBinary::decodeText( text, decodedText ) == false )
            {
                SW_LOG_ERROR_ID( "AssetLayer.CookedBroken", "'%#': the cooked document is broken - its layers cannot be laid over it", id );
                return false;
            }
            if ( compose( decodedText, id, outText, outbComposed ) == false )
                return false;
            if ( outbComposed == false )
                outText = std::move( decodedText ); // 층의 조건이 모두 거짓이다 — 되살린 글이 결과다
            outbComposed = true;
            return true;
        }
        // 1. 부모
        string parentText;
        bool   bParents = false;
        if ( _pParentRule->_pComposeParents( text, id, *this, parentText, bParents ) == false )
            return false;
        string current = bParents ? std::move( parentText ) : string{};
        bool   bText   = bParents; // `current` 가 글을 들었는가(아니면 원문 `text` 그대로다)

        // 2. 조건 — 팩 쿠킹은 쿠킹 축만 풀고, 읽기는 모두 푼다(쿠킹 축 값은 런타임도 같다).
        const bool        bCook = _pParentRule->_bPackCook;
        const AssetTagSet tags  = _pTagOverride != nullptr ? engine::EngineScopeUtil::getSubsystem<AssetTags>().captureWith( *_pTagOverride ) : engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
        vector<string>    listLoadTag;
        string            conditionText;
        bool              bConditions = false;
        if ( tryResolveConditions( bText ? string_view( current ) : text, id, bCook ? AssetTagTiming::Cook : AssetTagTiming::Load, tags, conditionText, bConditions, listLoadTag ) == false )
            return false;
        if ( bConditions )
        {
            current = std::move( conditionText );
            bText   = true;
        }

        // 3. 덮어쓰기 층 — 에셋 id 로 읽을 때만 얹는다.
        bool bLayered = false;
        if ( bCook == false && readGeneration.has_value() )
        {
            if ( bText == false )
                current = string{ text };
            if ( AssetComposerInternal::composeLayers( *this, tags, current, bLayered, listLoadTag ) == false )
                return false;
            bText = bText || bLayered;
            // 바꿔 끼운 태그로 합친 것은 합성 기록에 적지 않는다 — 기록 · 접속 대조는 엔진 태그로 읽은 결과다(같은 id 의 엔진 합성을 덮지 않게).
            // 다시 읽기 의존은 따로 적는다 — 변형만 읽은 리소스도 엔진 태그가 바뀌면 다시 읽힌다(언리얼 에디터 미리보기 플랫폼 · Godot 기능 태그 덮기와 같은 몫).
            if ( _pTagOverride == nullptr )
                engine::EngineScopeUtil::getSubsystem<AssetComposition>().record( *readGeneration, _assetID.view(), listLoadTag, bLayered, bText ? string_view( current ) : text );
            else
                engine::EngineScopeUtil::getSubsystem<AssetComposition>().recordVariant( *readGeneration, _assetID.view(), listLoadTag );
        }
        if ( bText )
        {
            outText      = std::move( current );
            outbComposed = true;
        }
        return true;
    }

    bool AssetComposer::mergeLayer( string_view layerText, string_view layerID, string_view assetID, string& inoutText ) const
    {
        XMLDocument layerDoc;
        if ( layerDoc.parse( layerText, layerID ) == false )
        {
            SW_LOG_ERROR_ID( "AssetLayer.NotXML2", "Asset layer '%#' could not be parsed: %#", layerID, layerDoc.getLastError() );
            return false;
        }
        // 층 파일만 읽어도 무엇을 덮는지 보이게 부모를 적게 한다. 같은 경로 규칙과 다른 대상을 적으면 읽는 이와 로더가 다른 부모를 보게 된다.
        const XMLNode     root     = layerDoc.getRoot();
        const string_view baseText = root.getAttributeText( AssetXMLFormat::kBaseAttribute );
        if ( baseText.empty() )
        {
            SW_LOG_ERROR_ID( "AssetLayer.NoBase", "Asset layer '%#' does not write %# - a layer names the asset it lies over ('%#')", layerID, AssetXMLFormat::kBaseAttribute, assetID );
            return false;
        }
        if ( AssetIDKey( DataInheritance::resolveBaseText( baseText ) ) != AssetIDKey( assetID ) )
        {
            SW_LOG_ERROR_ID( "AssetLayer.BaseMismatch", "Asset layer '%#' writes %#=\"%#\" but lies over '%#' - its base must be that asset", layerID, AssetXMLFormat::kBaseAttribute, baseText, assetID );
            return false;
        }
        root.setAttribute( AssetXMLFormat::kBaseAttribute, assetID ); // GUID 로 적은 부모도 아래 출처가 아는 id 로 맞춘다
        AssetLayerBaseSource source{ assetID, inoutText };
        string               mergedText;
        if ( _pParentRule->_pFlattenLayer( layerDoc.saveToString(), layerID, *this, source, mergedText ) == false )
        {
            SW_LOG_ERROR_ID( "AssetLayer.NotMerged", "Asset layer '%#' could not be laid over '%#' - the asset is not loaded", layerID, assetID );
            return false;
        }
        inoutText = std::move( mergedText );
        return true;
    }

    bool AssetComposer::tryResolveConditions( string_view text, string_view id, AssetTagTiming resolvedTiming, const AssetTagSet& tags, string& outText, bool& outbChanged,
                                              vector<string>& inoutListLoadTag )
    {
        using Internal = AssetComposerInternal;
        outbChanged    = false;
        // 조건을 적지 않은 파일(거의 전부)은 글 검색 한 번으로 끝난다 — 런타임 읽기마다 지나는 자리다.
        if ( text.find( DataInheritance::kWhenElement ) == string_view::npos || DataInheritance::isLikelyXMLText( text ) == false )
            return true;
        XMLDocument doc;
        if ( doc.parse( text, id ) == false )
        {
            SW_LOG_ERROR_ID( "AssetCondition.NotXML", "'%#' could not be parsed: %#", id, doc.getLastError() );
            return false;
        }
        const XMLNode root = doc.getRoot();
        if ( root.isValid() == false )
            return true;
        Internal::Decision rootDecision;
        bool               bChanged = false;
        if ( Internal::tryResolveElementConditions( root, id, resolvedTiming, tags, rootDecision, bChanged, inoutListLoadTag ) == false )
            return false;
        if ( rootDecision._bRemoved == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "AssetCondition.RootRemoved", "'%#': a condition removes the root <%#> - an asset cannot remove itself", id, root.getName() );
            return false;
        }
        XMLDocument outDoc;
        if ( Internal::writeResolved( root, rootDecision, outDoc.appendRoot( root.getName() ), id, resolvedTiming, tags, bChanged, inoutListLoadTag ) == false )
            return false;
        if ( bChanged == false )
            return true;
        outText     = outDoc.saveToString();
        outbChanged = true;
        return true;
    }
} // namespace sw
