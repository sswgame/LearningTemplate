#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetComposer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIDKey.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogInheritance.h"
#include "Engine/Data/Serialization/Inherit/DataInheritanceSchemaRegistry.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/XML/XMLBinary.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief 문맥 종류 하나가 부모를 합치고 층을 얹는 법입니다. */
    struct AssetComposeContext::ParentRule
    {
        bool ( *_pComposeParents )( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed );
        /** @brief 층 파일(부모를 적었다)을 @p source 의 부모 위에 얹습니다. 규칙은 읽는 쪽의 형식에서 옵니다. */
        bool ( *_pFlattenLayer )( string_view layerText, string_view layerID, const AssetComposeContext& context, DataInheritanceSource& source, string& outText );
        bool _bPackCook; ///< 팩 쿠킹 문맥이다 — 쿠킹 축 조건만 풀고 층을 얹지 않는다
    };

    namespace
    {
        /** @brief 층 파일의 부모(@p baseID)는 지금까지 합친 글로 답하고, 나머지 부모(다른 파일의 카탈로그 항목)는 에셋으로 읽습니다. */
        class AssetLayerBaseSource final : public DataInheritanceSource
        {
        public:
            AssetLayerBaseSource( string_view baseID, string_view baseText )
                : DataInheritanceSource{ engine::EngineScopeUtil::getSubsystem<AssetComposition>().findInheritanceMaxDepth() }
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
                return XMLReadUtil::readText( AssetID{ assetID }, outText );
            }

        private:
            string _baseID;
            string _baseText;
        };

        struct AssetComposerInternal
        {
            /** @brief 조건 원소(`_when`) 읽기입니다. 푸는 단계와 되돌리는 저장이 같은 판정을 쓴다. */

            /** @brief 조건의 시험(`if`) · 동작(`op`) 속성이면 true 입니다. 나머지 속성은 조건이 바꾸는 값이다. */
            [[nodiscard]] static bool isConditionAttribute( const XMLNode::Attribute& attribute )
            {
                return attribute.isNamed( DataInheritance::kIfAttribute ) || attribute.isNamed( DataInheritance::kOpAttribute );
            }

            /** @brief @p element 안의 조건 원소 @p when 의 시험을 읽어 짓습니다. 시험이 없거나 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool readTest( const XMLNode& when, const XMLNode& element, string_view id, AssetTags::TagTest& outTest )
            {
                const utf8* pTest = when.findAttribute( DataInheritance::kIfAttribute );
                if ( pTest == nullptr )
                {
                    SW_LOG_ERROR_ID( "AssetCondition.NoTest", "'%#': <%#> in <%#> has no %#", id, DataInheritance::kWhenElement, element.getName(), DataInheritance::kIfAttribute );
                    return false;
                }
                return AssetTags::compileTest( pTest, id, outTest );
            }

            /** @brief 조건 단계입니다. 원소마다 자기 `_when` 을 풀어 속성을 바꾸거나 원소를 빼고, 자식은 위에서 아래로 같은 일을 합니다. */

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
                    if ( AssetComposerInternal::readTest( when, element, id, test ) == false )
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
                        bSetsValue = bSetsValue || AssetComposerInternal::isConditionAttribute( attribute ) == false;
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
                        if ( AssetComposerInternal::isConditionAttribute( attribute ) == false )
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

            /** @brief 저장할 글에 원본의 조건을 되돌리는 일입니다(`AssetComposer::restoreConditions`). */

            /** @brief 원소에 적힌 조건 하나입니다. */
            struct When
            {
                XMLNode _node;
                uint8   _bTrue   : 1;
                uint8   _bRemove : 1;

                When()
                    : _node{}
                    , _bTrue{ SW_FALSE }
                    , _bRemove{ SW_FALSE }
                {
                }
            };

            /** @brief @p element 의 조건을 지금 태그로 풀어 적힌 차례로 모읍니다. 틀린 조건은 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool readWhenElements( const XMLNode& element, string_view id, const AssetTagSet& tags, vector<When>& outListWhen )
            {
                for ( const XMLNode node : element.children( DataInheritance::kWhenElement ) )
                {
                    AssetTags::TagTest test;
                    if ( AssetComposerInternal::readTest( node, element, id, test ) == false )
                        return false;
                    When& when    = outListWhen.emplace_back();
                    when._node    = node;
                    when._bTrue   = test.evaluate( tags ) ? SW_TRUE : SW_FALSE;
                    when._bRemove = node.getAttributeText( DataInheritance::kOpAttribute ) == DataInheritance::kOpRemove ? SW_TRUE : SW_FALSE;
                }
                return true;
            }

            /** @brief 칸 @p name 을 정한 조건(참인 것 중 마지막)의 차례입니다. 없으면 비어 있습니다. */
            [[nodiscard]] static optional<uint32> findWinner( const vector<When>& listWhen, string_view name )
            {
                for ( size_t index = listWhen.size(); index > 0; --index )
                {
                    const When& when = listWhen[index - 1];
                    if ( when._bTrue == SW_TRUE && when._node.findAttribute( string( name ).c_str() ) != nullptr )
                        return static_cast<uint32>( index - 1 );
                }
                return nullopt;
            }

            /** @brief 아래 어디든 조건이 있으면 true 입니다. */
            [[nodiscard]] static bool hasConditions( const XMLNode& element )
            {
                for ( const XMLNode child : element.children() )
                {
                    if ( DataInheritance::isWhenElement( child ) )
                        return true;
                    if ( child.isElement() && hasConditions( child ) )
                        return true;
                }
                return false;
            }

            /** @brief 같은 값의 속성 수입니다. */
            [[nodiscard]] static uint32 countSameAttributes( const XMLNode& left, const XMLNode& right )
            {
                uint32 count = 0;
                for ( XMLNode::Attribute attribute = left.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    const utf8* pOther = right.findAttribute( attribute.getName() );
                    if ( pOther != nullptr && string_view( pOther ) == string_view( attribute.getValue() ) )
                        ++count;
                }
                return count;
            }

            /** @brief 원본 자식 하나가 사본에서 어떻게 되었는가입니다. */
            struct SourceChild
            {
                XMLNode _node;
                int32   _targetIndex;  ///< 짝인 사본 자식의 차례. 음수면 짝이 없다
                uint8   _bRemoved : 1; ///< 참인 조건이 뺐다(사본에 없다)
                uint8   _bWritten : 1; ///< 결과에 썼다

                SourceChild()
                    : _node{}
                    , _targetIndex{ constant::invalid_index::kInt32 }
                    , _bRemoved{ SW_FALSE }
                    , _bWritten{ SW_FALSE }
                {
                }
            };

            /** @brief 원본 자식을 사본 자식과 짝짓습니다. 같은 이름 안에서 같은 값의 속성이 가장 많은 것이 짝이고, 그 이름이 양쪽에 하나뿐이면 값이 모두 달라도 짝이다. */
            [[nodiscard]] static bool pairChildren( const vector<XMLNode>& listTarget, vector<SourceChild>& inoutListSource, string_view id )
            {
                vector<uint8> listUsed( listTarget.size(), SW_FALSE );
                const auto    countNamed = []( auto&& getNode, size_t count, string_view name )
                {
                    uint32 total = 0;
                    for ( size_t index = 0; index < count; ++index )
                    {
                        total += string_view( getNode( index ).getName() ) == name ? 1u : 0u;
                    }
                    return total;
                };
                const auto getTarget = [&listTarget]( size_t index ) -> const XMLNode&
                { return listTarget[index]; };
                const auto getSource = [&inoutListSource]( size_t index ) -> const XMLNode&
                { return inoutListSource[index]._node; };
                for ( SourceChild& source : inoutListSource )
                {
                    if ( source._bRemoved == SW_TRUE )
                        continue;
                    const string_view name      = source._node.getName();
                    int32             bestIndex = constant::invalid_index::kInt32;
                    uint32            bestScore = 0;
                    uint8             bTied     = SW_FALSE;
                    const bool        bOnlyPair = countNamed( getTarget, listTarget.size(), name ) == 1u && countNamed( getSource, inoutListSource.size(), name ) == 1u;
                    const bool        bNoValues = source._node.getFirstAttribute().isValid() == false;
                    for ( size_t index = 0; index < listTarget.size(); ++index )
                    {
                        if ( listUsed[index] == SW_TRUE || string_view( listTarget[index].getName() ) != name )
                            continue;
                        const uint32 score           = countSameAttributes( source._node, listTarget[index] );
                        const bool   bFirstCandidate = score > 0u || bOnlyPair || bNoValues;
                        if ( bestIndex < 0 ? bFirstCandidate : score > bestScore )
                        {
                            bestIndex = static_cast<int32>( index );
                            bestScore = score;
                            bTied     = SW_FALSE;
                        }
                        else if ( bestIndex >= 0 && score == bestScore )
                        {
                            bTied = SW_TRUE;
                        }
                    }
                    // 조건이 엉뚱한 원소에 붙으면 데이터가 조용히 틀어진다 — 짐작하지 않고 저장을 거절한다.
                    if ( bTied == SW_TRUE && hasConditions( source._node ) )
                    {
                        SW_LOG_ERROR_ID( "AssetCondition.SaveAmbiguousElement", "'%#': <%#> holds a condition and matches several saved elements equally - not saved. Edit the conditions in the file", id, name );
                        return false;
                    }
                    if ( bestIndex >= 0 )
                    {
                        source._targetIndex                        = bestIndex;
                        listUsed[static_cast<size_t>( bestIndex )] = SW_TRUE;
                    }
                }
                return true;
            }

            /** @brief 짝이 없는 조건 든 원본 원소를 남기는가입니다. 목록 원소(같은 이름이 또 있거나 `item` · `_list…` 아래)는 지운 것이고, 차이 저장은 부모와 같아 빠진 것일 수 있다. */
            [[nodiscard]] static bool shouldKeepUnpaired( const XMLNode& source, const XMLNode& sourceParent, const vector<XMLNode>& listTarget, bool bDelta )
            {
                if ( hasConditions( source ) == false )
                    return false;
                if ( bDelta )
                    return true;
                const string_view name           = source.getName();
                const string_view parentName     = sourceParent.getName();
                const uint32      sameNamed      = sourceParent.children( source.getName() ).count();
                const bool        bTargetHasSame = ContainerUtil::containsIf( listTarget, [name]( const XMLNode& target )
                { return string_view( target.getName() ) == name; } );
                return sameNamed <= 1u && bTargetHasSame == false && StringUtil::startsWith( parentName, "_list" ) == false;
            }

            /**
             * @brief 사본 자식마다 칸을 빼지 않은 글의 짝을 찾습니다. 뺀 글은 칸 · 원소를 빼기만 하므로 사본 자식은 빼지 않은 자식의 부분 열이다 —
             *        차례대로 이름이 같고 사본의 칸이 모두 같은 값으로 든 첫 원소가 짝이다. 짝이 없으면 무효 노드입니다(그 아래는 빠진 칸을 "그대로" 로 본다).
             */
            static void pairCompleteChildren( const vector<XMLNode>& listTarget, const XMLNode& complete, vector<XMLNode>& outListComplete )
            {
                outListComplete.assign( listTarget.size(), XMLNode{} );
                if ( complete.isValid() == false )
                    return;
                XMLNode candidate = complete.findChild();
                for ( size_t index = 0; index < listTarget.size(); ++index )
                {
                    for ( ; candidate.isValid(); candidate = candidate.findNextSibling() )
                    {
                        if ( candidate.isElement() == false || string_view( candidate.getName() ) != string_view( listTarget[index].getName() ) )
                            continue;
                        uint32 attributeCount = 0;
                        for ( XMLNode::Attribute attribute = listTarget[index].getFirstAttribute(); attribute; attribute = attribute.getNext() )
                        {
                            ++attributeCount;
                        }
                        if ( countSameAttributes( listTarget[index], candidate ) == attributeCount )
                            break;
                    }
                    if ( candidate.isValid() == false )
                        return; // 남은 사본 자식은 짝이 없다
                    outListComplete[index] = candidate;
                    candidate              = candidate.findNextSibling();
                }
            }

            /** @brief 원본 @p source 의 조건을 사본 @p target 에 되돌려 @p outValue 에 씁니다. @p complete 는 사본의 칸을 빼지 않은 짝입니다(없으면 무효 노드). */
            [[nodiscard]] static bool writeRestored( const XMLNode& source, const XMLNode& target, const XMLNode& complete, const XMLNode& outValue, string_view id, const AssetTagSet& tags, bool bDelta )
            {
                vector<When> listWhen;
                if ( readWhenElements( source, id, tags, listWhen ) == false )
                    return false;
                // 1. 칸: 참인 조건이 정한 칸은 원본의 값으로 되돌린다.
                for ( XMLNode::Attribute attribute = target.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    if ( findWinner( listWhen, attribute.getName() ).has_value() == false )
                        outValue.setAttribute( attribute.getName(), attribute.getValue() );
                }
                for ( XMLNode::Attribute attribute = source.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                {
                    if ( findWinner( listWhen, attribute.getName() ).has_value() )
                        outValue.setAttribute( attribute.getName(), attribute.getValue() );
                }
                if ( StringUtil::isNullOrEmpty( target.getText() ) == false )
                    outValue.setValue( target.getText() );
                // 2. 조건: 그대로 남기되, 참인 조건이 정한 칸을 편집했으면 그 값이 조건의 값이다.
                for ( size_t index = 0; index < listWhen.size(); ++index )
                {
                    const XMLNode clone = outValue.appendClone( listWhen[index]._node );
                    for ( XMLNode::Attribute attribute = listWhen[index]._node.getFirstAttribute(); attribute; attribute = attribute.getNext() )
                    {
                        if ( AssetComposerInternal::isConditionAttribute( attribute ) || findWinner( listWhen, attribute.getName() ) != static_cast<uint32>( index ) )
                            continue;
                        // 사본이 칸을 뺐으면(기본값 · 부모와 같다) 빼지 않은 글의 값이 편집한 값이다 — 기본값으로 되돌린 편집도 조건에 든다.
                        const utf8* pEdited = target.findAttribute( attribute.getName() );
                        if ( pEdited == nullptr && complete.isValid() )
                            pEdited = complete.findAttribute( attribute.getName() );
                        if ( pEdited != nullptr )
                            clone.setAttribute( attribute.getName(), pEdited );
                    }
                }
                // 3. 자식: 사본의 차례를 따르고, 사본에 없는 원본 원소는 원본에서 앞선 짝 뒤에 둔다.
                vector<XMLNode> listTarget;
                for ( const XMLNode child : target.children() )
                {
                    if ( child.isElement() )
                        listTarget.push_back( child );
                }
                vector<SourceChild> listSource;
                for ( const XMLNode child : source.children() )
                {
                    if ( child.isElement() == false || DataInheritance::isWhenElement( child ) )
                        continue;
                    vector<When> listChildWhen;
                    if ( readWhenElements( child, id, tags, listChildWhen ) == false )
                        return false;
                    SourceChild& entry = listSource.emplace_back();
                    entry._node        = child;
                    entry._bRemoved    = ContainerUtil::containsIf( listChildWhen, []( const When& when )
                    { return when._bTrue == SW_TRUE && when._bRemove == SW_TRUE; } )
                                           ? SW_TRUE
                                           : SW_FALSE;
                }
                if ( pairChildren( listTarget, listSource, id ) == false )
                    return false;
                vector<XMLNode> listComplete;
                pairCompleteChildren( listTarget, complete, listComplete );
                const auto writeUnpairedBefore = [&]( size_t endIndex )
                {
                    for ( size_t index = 0; index < endIndex; ++index )
                    {
                        SourceChild& entry = listSource[index];
                        if ( entry._bWritten == SW_TRUE || entry._targetIndex >= 0 )
                            continue;
                        entry._bWritten = SW_TRUE;
                        if ( entry._bRemoved == SW_TRUE || shouldKeepUnpaired( entry._node, source, listTarget, bDelta ) )
                            (void)outValue.appendClone( entry._node );
                    }
                };
                for ( size_t targetIndex = 0; targetIndex < listTarget.size(); ++targetIndex )
                {
                    const XMLNode& child       = listTarget[targetIndex];
                    size_t         sourceIndex = listSource.size();
                    for ( size_t index = 0; index < listSource.size(); ++index )
                    {
                        if ( listSource[index]._targetIndex == static_cast<int32>( targetIndex ) )
                            sourceIndex = index;
                    }
                    if ( sourceIndex == listSource.size() )
                    {
                        (void)outValue.appendClone( child ); // 편집이 더한 원소
                        continue;
                    }
                    writeUnpairedBefore( sourceIndex );
                    if ( writeRestored( listSource[sourceIndex]._node, child, listComplete[targetIndex], outValue.appendChild( child.getName() ), id, tags, bDelta ) == false )
                        return false;
                }
                writeUnpairedBefore( listSource.size() );
                return true;
            }

            /** @brief 루트 이름으로 합치기 규칙을 찾을 표와 차례입니다. 읽는 문맥마다 볼 표가 다르다(쿠커는 리플렉션을 보지 않는다). */
            ENUM()
            enum class MergeRuleOrder : uint8
            {
                DocumentOnly,           ///< 문서 표만(리플렉션 형식 — 표가 코드와 같은지는 테스트가 본다)
                CatalogThenDocument,    ///< 카탈로그 표 → 문서 표(층 파일)
                DocumentThenRegistered, ///< 문서 표 → 코드에 등록한 합치기(팩 쿠킹)
            };

            /**
             * @brief 루트 이름 @p rootName 의 합치기 규칙을 @p order 차례로 찾아 펼칩니다. 규칙 고르기는 이 한 곳이다.
             * @param outbFound 규칙이 있었으면(또는 표 읽기가 실패했으면) true 입니다. false 면 규칙이 없고, 알림은 부르는 쪽이 문맥에 맞게 남긴다.
             */
            [[nodiscard]] static bool flattenByRule( string_view text, string_view id, string_view rootName, const MergeRuleOrder order, DataInheritanceSource& source, string& outText,
                                                     bool& outbFound )
            {
                outbFound = true;
                DataInheritanceSchema schema{ rootName };
                bool                  bListed = false;
                if ( order == MergeRuleOrder::CatalogThenDocument )
                {
                    if ( DataCatalogInheritance::loadRule( DataInheritanceRuleType::Catalog, rootName, schema, bListed ) == false )
                        return false;
                    if ( bListed )
                        return DataCatalogInheritance::flatten( text, id, schema, source, outText );
                }
                if ( DataCatalogInheritance::loadRule( DataInheritanceRuleType::Document, rootName, schema, bListed ) == false )
                    return false;
                if ( bListed )
                    return DataInheritance::flatten( text, id, schema, source, outText );
                if ( order == MergeRuleOrder::DocumentThenRegistered )
                {
                    // 표는 대소문자를 무시해 찾는다. 뒤 조건은 늘 참이고, 철자가 갈렸으면 다른 이름 비교처럼 경고를 남긴다.
                    const DataInheritanceSchemaEntry* pEntry = DataInheritanceSchemaRegistry::find( rootName );
                    if ( pEntry != nullptr && hashed_string::matchesWrittenName( rootName, pEntry->_pRootName ) )
                        return pEntry->_pfnMerge != nullptr ? pEntry->_pfnMerge( text, id, source, outText ) : DataInheritance::flatten( text, id, pEntry->_pfnMakeSchema(), source, outText );
                }
                outbFound = false;
                return false;
            }

            /** @brief 쿠킹본만 읽는 구성에서 `_base` 가 남아 있으면 오류를 남기고 false 입니다 — 런타임은 펼친 결과만 읽는다(`PackCooker`). */
            [[nodiscard]] static bool validateRuntimeFlatten( string_view id )
            {
                if ( AssetIO::usesSource() )
                    return true;
                SW_LOG_ERROR_ID( "DataInheritance.NotFlattened", "'%#' still has %# in cooked content - the pack cook flattens it (PackCooker)", id, DataInheritance::kBaseAttribute );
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
             * @brief 루트 이름으로 규칙을 찾아 펼칩니다. 문서 표 → 합치기 함수 → 손 형식 차례입니다. 모두 없으면 오류입니다.
             * @details 리플렉션 형식의 규칙은 문서 표에만 있다 — 쿠커는 대상마다 지어진 형식이 다르고(서버는 Renderer 를 짓지 않는다) 게임 모듈을 올리기 전에 돈다. 표가 코드와 같은지는 `AssetComposerTest` 가 본다.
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
                const bool        bMerged  = flattenByRule( text, id, rootName, MergeRuleOrder::DocumentThenRegistered, source, outText, bFound );
                outbComposed               = true;
                if ( bFound )
                    return bMerged;
                // 리플렉션 형식은 보지 않는다 — 쿠킹 프로세스에 어떤 형식이 지어졌는지(서버는 Renderer 가 없다 · 게임 모듈은 아직 없다)에 쿠킹본이 갈리면 안 된다.
                SW_LOG_ERROR_ID( "DataInheritance.NoSchema", "'%#': <%#> has %# but no merge rule the cook can see - add a <Document> row to %# (the cook does not read reflection)", id, rootName,
                                 DataInheritance::kBaseAttribute, DataCatalogInheritance::kTableAssetID );
                return false;
            }

            // ------------------------------------------------------------------------------
            // 문맥별 부모 단계와 층 얹기 — `getParentRuleOps` 의 표가 고른다.
            // ------------------------------------------------------------------------------

            [[nodiscard]] static bool composeByCatalogTable( string_view text, string_view id, const AssetComposeContext& /*context*/, string& outText, bool& outbComposed )
            {
                // 쿠킹본만 읽는 구성은 펼친 결과만 있으므로 보지 않는다(남은 `_base` 는 읽기의 모르는 칸 오류다).
                if ( text.find( DataInheritance::kBaseAttribute ) == string_view::npos || AssetIO::usesSource() == false )
                    return true;
                DataInheritanceAssetSource source;
                return DataCatalogInheritance::flattenIfListed( text, id, source, outbComposed, outText );
            }

            [[nodiscard]] static bool composeBySchema( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                return flattenFromAssets( text, id, context._pfnMakeSchema(), outText );
            }

            [[nodiscard]] static bool composeByType( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                // 쿠커와 같은 규칙을 쓴다 — 리플렉션 형식의 규칙은 문서 표에만 있다(쿠커는 리플렉션을 보지 않는다). 표에 없으면 개발 실행도 쿠킹처럼 멈춰야 쿠킹에서야 드러나지 않는다.
                // 표가 리플렉션과 같은지는 `AssetComposerTest.DocumentTableMatchesReflection` 이 본다.
                if ( validateRuntimeFlatten( id ) == false )
                    return false;
                const utf8*                pRootName = context._pTypeInfo->_name.c_str();
                DataInheritanceAssetSource source;
                bool                       bFound  = false;
                const bool                 bMerged = flattenByRule( text, id, pRootName, MergeRuleOrder::DocumentOnly, source, outText, bFound );
                if ( bFound )
                    return bMerged;
                SW_LOG_ERROR_ID( "DataInheritance.NoSchema", "'%#': <%#> has %# but no <Document> row in %# - the cook could not flatten it either", id, pRootName, DataInheritance::kBaseAttribute,
                                 DataCatalogInheritance::kTableAssetID );
                return false;
            }

            [[nodiscard]] static bool composeByMerge( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed )
            {
                if ( DataInheritance::findBasePath( text ).empty() )
                    return true;
                outbComposed = true;
                if ( validateRuntimeFlatten( id ) == false )
                    return false;
                DataInheritanceAssetSource source;
                return context._pfnMerge( text, id, source, outText );
            }

            [[nodiscard]] static bool composeByRootName( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed )
            {
                if ( DataCatalogInheritance::flattenIfListed( text, id, *context._pSource, outbComposed, outText ) == false )
                    return false;
                if ( outbComposed || DataInheritance::findBasePath( text ).empty() )
                    return true;
                return flattenByRootName( text, id, *context._pSource, outText, outbComposed );
            }

            [[nodiscard]] static bool layerBySchema( string_view layerText, string_view layerID, const AssetComposeContext& context, DataInheritanceSource& source, string& outText )
            {
                return DataInheritance::flatten( layerText, layerID, context._pfnMakeSchema(), source, outText );
            }

            [[nodiscard]] static bool layerByType( string_view layerText, string_view layerID, const AssetComposeContext& context, DataInheritanceSource& source, string& outText )
            {
                return DataInheritance::flatten( layerText, layerID, DataInheritanceSchema::makeFromType( *context._pTypeInfo ), source, outText );
            }

            [[nodiscard]] static bool layerByMerge( string_view layerText, string_view layerID, const AssetComposeContext& context, DataInheritanceSource& source, string& outText )
            {
                return context._pfnMerge( layerText, layerID, source, outText );
            }

            [[nodiscard]] static bool layerByCatalogTable( string_view layerText, string_view layerID, const AssetComposeContext& /*context*/, DataInheritanceSource& source,
                                                           string& outText )
            {
                XMLDocument doc;
                if ( doc.parse( layerText, layerID ) == false )
                {
                    SW_LOG_ERROR_ID( "AssetLayer.NotXML", "Asset layer '%#' could not be parsed: %#", layerID, doc.getLastError() );
                    return false;
                }
                const string_view rootName = doc.getRoot().getName();
                bool              bFound   = false;
                const bool        bMerged  = flattenByRule( layerText, layerID, rootName, MergeRuleOrder::CatalogThenDocument, source, outText, bFound );
                if ( bFound )
                    return bMerged;
                SW_LOG_ERROR_ID( "AssetLayer.NoRule", "Asset layer '%#': <%#> has no merge rule - add it to %# or read it through its own reader", layerID, rootName,
                                 DataCatalogInheritance::kTableAssetID );
                return false;
            }

            /** @brief 팩 쿠킹은 층을 얹지 않는다 — 층은 읽을 때 합친다. */
            [[nodiscard]] static bool layerInPackCook( string_view /*layerText*/, string_view layerID, const AssetComposeContext& /*context*/, DataInheritanceSource& /*source*/,
                                                       string& /*outText*/ )
            {
                SW_LOG_ERROR_ID( "AssetLayer.CookContext", "Asset layer '%#' reached the pack cook - layers are composed at load", layerID );
                return false;
            }

            // 문맥마다의 줄이다. 리플렉션 형식의 층은 리플렉션에서 규칙을 만든다(코드가 곁에 있으니 표를 읽지 않는다). 표와 리플렉션이 같은지는
            // `AssetComposerTest.DocumentTableMatchesReflection` 이 본다. 카탈로그 표 문맥은 표를 읽는다 — 표는 엔진 팩에 담겨 배포 런타임의 층(DLC · 모드)도 읽는다.
            static constexpr AssetComposeContext::ParentRule kCatalogTable{ &composeByCatalogTable, &layerByCatalogTable, false }; ///< 카탈로그 표에 있는 루트만 펼친다. 나머지 `_base` 는 읽는 쪽 몫이다(`XMLDocument::parseData`)
            static constexpr AssetComposeContext::ParentRule kKnownSchema{ &composeBySchema, &layerBySchema, false };              ///< 읽는 쪽이 아는 손 규칙으로 펼친다
            static constexpr AssetComposeContext::ParentRule kKnownType{ &composeByType, &layerByType, false };                    ///< 읽는 쪽이 아는 리플렉션 형식으로 펼친다
            static constexpr AssetComposeContext::ParentRule kKnownMerge{ &composeByMerge, &layerByMerge, false };                 ///< 읽는 쪽이 아는 합치기 함수로 펼친다(칸 규칙으로 풀리지 않는 형식)
            static constexpr AssetComposeContext::ParentRule kRootName{ &composeByRootName, &layerInPackCook, true };              ///< 루트 이름으로 규칙을 찾아 펼친다(팩 쿠커)

            /** @brief 에셋 id 로 읽는 문맥에 얹을 층 파일이 하나라도 있으면 true 입니다. */
            [[nodiscard]] static bool hasLayer( const AssetComposeContext& context )
            {
                if ( context._assetID.isEmpty() )
                    return false;
                return ContainerUtil::containsIf( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers(), [&context]( const string& root )
                { return AssetIO::hasAsset( AssetID{ AssetLayers::makeLayerAssetID( root, context._assetID.view() ) } ); } );
            }

            /**
             * @brief 덮어쓰기 층 단계입니다. 층마다 `<뿌리>/<id>` 가 있으면 그 파일의 조건을 풀고 지금까지 합친 글을 부모로 얹습니다.
             * @return 층 파일의 부모(`_base`)가 없거나 그 에셋이 아니거나, 합치지 못하면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool composeLayers( const AssetComposeContext& context, const AssetTagSet& tags, string& inoutText, bool& outbLayered, vector<string>& inoutListLoadTag )
            {
                const string_view assetID = context._assetID.view();
                for ( const string& root : engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() )
                {
                    const AssetID layerID{ AssetLayers::makeLayerAssetID( root, assetID ) };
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
                    if ( AssetComposer::mergeLayer( bResolved ? string_view( resolvedText ) : string_view( layerText ), layerID.view(), context, assetID, inoutText ) == false )
                        return false;
                    outbLayered = true;
                }
                return true;
            }
        };
    } // namespace

    AssetComposeContext AssetComposeContext::withAsset( const AssetID& assetID ) const
    {
        SW_ASSERT( _pParentRule->_bPackCook == false && "the pack cook reads files, not resources - layers are composed at load" );
        AssetComposeContext context = *this;
        context._assetID            = assetID;
        return context;
    }

    AssetComposeContext AssetComposeContext::withTagOverride( const AssetTagSet& overrideTags ) const
    {
        SW_ASSERT( _pParentRule->_bPackCook == false && "the pack cook resolves cook axes only - a preview context never reaches it" );
        AssetComposeContext context = *this;
        context._pTagOverride       = overrideTags.getTags().empty() ? nullptr : &overrideTags;
        return context;
    }

    AssetComposeContext AssetComposeContext::forDocument()
    {
        return AssetComposeContext{ &AssetComposerInternal::kCatalogTable, nullptr, nullptr, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposeContext AssetComposeContext::forSchema( DataInheritance::MakeSchemaFunction pfnMakeSchema )
    {
        return AssetComposeContext{ &AssetComposerInternal::kKnownSchema, pfnMakeSchema, nullptr, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposeContext AssetComposeContext::forType( const TypeInfo& typeInfo )
    {
        return AssetComposeContext{ &AssetComposerInternal::kKnownType, nullptr, &typeInfo, nullptr, nullptr, AssetID{}, nullptr };
    }

    AssetComposeContext AssetComposeContext::forMerge( DataInheritance::MergeFunction pfnMerge )
    {
        return AssetComposeContext{ &AssetComposerInternal::kKnownMerge, nullptr, nullptr, pfnMerge, nullptr, AssetID{}, nullptr };
    }

    AssetComposeContext AssetComposeContext::forPackCook( DataInheritanceSource& source )
    {
        return AssetComposeContext{ &AssetComposerInternal::kRootName, nullptr, nullptr, nullptr, &source, AssetID{}, nullptr };
    }

    bool AssetComposer::compose( string_view text, string_view id, const AssetComposeContext& context, string& outText, bool& outbComposed )
    {
        outbComposed = false;
        // 태그 · 층을 보기 전에 세대를 잡는다. 기록할 때까지 온 변경 알림은 기록이 알아채 이 에셋을 다시 읽는다.
        const optional<AssetComposition::ReadGeneration> readGeneration = context._assetID.isEmpty() ? nullopt : optional<AssetComposition::ReadGeneration>{ engine::EngineScopeUtil::getSubsystem<AssetComposition>().beginRead() };
        if ( XMLBinary::isBinary( text ) )
        {
            // 이진 쿠킹본이다 — 부모 · 조건은 쿠커가 이미 풀었다. 얹을 층이 있을 때만 글로 되살려 같은 길을 지난다.
            if ( AssetComposerInternal::hasLayer( context ) == false )
            {
                if ( readGeneration.has_value() && context._pTagOverride == nullptr )
                    engine::EngineScopeUtil::getSubsystem<AssetComposition>().record( *readGeneration, context._assetID.view(), {}, false, text );
                return true;
            }
            string decodedText;
            if ( XMLBinary::decodeText( text, decodedText ) == false )
            {
                SW_LOG_ERROR_ID( "AssetLayer.CookedBroken", "'%#': the cooked document is broken - its layers cannot be laid over it", id );
                return false;
            }
            if ( compose( decodedText, id, context, outText, outbComposed ) == false )
                return false;
            if ( outbComposed == false )
                outText = std::move( decodedText ); // 층의 조건이 모두 거짓이다 — 되살린 글이 결과다
            outbComposed = true;
            return true;
        }
        // 1. 부모
        string parentText;
        bool   bParents = false;
        if ( context._pParentRule->_pComposeParents( text, id, context, parentText, bParents ) == false )
            return false;
        string current = bParents ? std::move( parentText ) : string{};
        bool   bText   = bParents; // `current` 가 글을 들었는가(아니면 원문 `text` 그대로다)

        // 2. 조건 — 팩 쿠킹은 쿠킹 축만 풀고, 읽기는 모두 푼다(쿠킹 축 값은 런타임도 같다).
        const bool        bCook = context._pParentRule->_bPackCook;
        const AssetTagSet tags  = context._pTagOverride != nullptr ? engine::EngineScopeUtil::getSubsystem<AssetTags>().captureWith( *context._pTagOverride ) : engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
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
            if ( AssetComposerInternal::composeLayers( context, tags, current, bLayered, listLoadTag ) == false )
                return false;
            bText = bText || bLayered;
            // 바꿔 끼운 태그로 합친 것은 합성 기록에 적지 않는다 — 기록 · 접속 대조는 엔진 태그로 읽은 결과다(같은 id 의 엔진 합성을 덮지 않게).
            // 다시 읽기 의존은 따로 적는다 — 변형만 읽은 리소스도 엔진 태그가 바뀌면 다시 읽힌다(언리얼 에디터 미리보기 플랫폼 · Godot 기능 태그 덮기와 같은 몫).
            if ( context._pTagOverride == nullptr )
                engine::EngineScopeUtil::getSubsystem<AssetComposition>().record( *readGeneration, context._assetID.view(), listLoadTag, bLayered, bText ? string_view( current ) : text );
            else
                engine::EngineScopeUtil::getSubsystem<AssetComposition>().recordVariant( *readGeneration, context._assetID.view(), listLoadTag );
        }
        if ( bText )
        {
            outText      = std::move( current );
            outbComposed = true;
        }
        return true;
    }

    bool AssetComposer::mergeLayer( string_view layerText, string_view layerID, const AssetComposeContext& context, string_view assetID, string& inoutText )
    {
        XMLDocument layerDoc;
        if ( layerDoc.parse( layerText, layerID ) == false )
        {
            SW_LOG_ERROR_ID( "AssetLayer.NotXML2", "Asset layer '%#' could not be parsed: %#", layerID, layerDoc.getLastError() );
            return false;
        }
        // 층 파일만 읽어도 무엇을 덮는지 보이게 부모를 적게 한다. 같은 경로 규칙과 다른 대상을 적으면 읽는 이와 로더가 다른 부모를 보게 된다.
        const XMLNode     root     = layerDoc.getRoot();
        const string_view baseText = root.getAttributeText( DataInheritance::kBaseAttribute );
        if ( baseText.empty() )
        {
            SW_LOG_ERROR_ID( "AssetLayer.NoBase", "Asset layer '%#' does not write %# - a layer names the asset it lies over ('%#')", layerID, DataInheritance::kBaseAttribute, assetID );
            return false;
        }
        if ( AssetIDKey( DataInheritance::resolveBaseText( baseText ) ) != AssetIDKey( assetID ) )
        {
            SW_LOG_ERROR_ID( "AssetLayer.BaseMismatch", "Asset layer '%#' writes %#=\"%#\" but lies over '%#' - its base must be that asset", layerID, DataInheritance::kBaseAttribute, baseText, assetID );
            return false;
        }
        root.setAttribute( DataInheritance::kBaseAttribute, assetID ); // GUID 로 적은 부모도 아래 출처가 아는 id 로 맞춘다
        AssetLayerBaseSource source{ assetID, inoutText };
        string               mergedText;
        if ( context._pParentRule->_pFlattenLayer( layerDoc.saveToString(), layerID, context, source, mergedText ) == false )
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

    bool AssetComposer::restoreConditions( const SaveText& text, string_view sourceText, string_view id, const AssetTagSet& tags, string& outText )
    {
        using Internal              = AssetComposerInternal;
        const string_view savedText = text.getText();
        outText                     = string{ savedText };
        if ( sourceText.find( DataInheritance::kWhenElement ) == string_view::npos || DataInheritance::isLikelyXMLText( sourceText ) == false )
            return true;
        XMLDocument sourceDoc;
        if ( sourceDoc.parse( sourceText, id ) == false || Internal::hasConditions( sourceDoc.getRoot() ) == false )
            return true; // 깨진 원본에는 지킬 조건이 없다 - 글자 `_when` 이 주석 · 값에 있었을 뿐이어도 여기로 온다
        XMLDocument savedDoc;
        const bool  bSavedHasRoot = savedDoc.parse( savedText, id );
        if ( bSavedHasRoot == false || string_view( savedDoc.getRoot().getName() ) != string_view( sourceDoc.getRoot().getName() ) )
        {
            SW_LOG_ERROR_ID( "AssetCondition.SaveShapeChanged", "'%#' holds asset conditions but the text to save has another root - not saved, the conditions would be lost", id );
            return false;
        }
        XMLDocument completeDoc;
        if ( completeDoc.parse( text.getCompleteText(), id ) == false || string_view( completeDoc.getRoot().getName() ) != string_view( savedDoc.getRoot().getName() ) )
        {
            SW_LOG_ERROR_ID( "AssetCondition.CompleteTextMismatch", "'%#': the complete text given with the text to save has another root - not saved", id );
            return false;
        }
        XMLDocument   outDoc;
        const bool    bDelta = savedDoc.getRoot().getAttributeText( DataInheritance::kBaseAttribute ).empty() == false;
        const XMLNode root   = outDoc.appendRoot( savedDoc.getRoot().getName() );
        if ( Internal::writeRestored( sourceDoc.getRoot(), savedDoc.getRoot(), completeDoc.getRoot(), root, id, tags, bDelta ) == false )
            return false;
        outText = outDoc.saveToString();
        return true;
    }

    bool AssetComposer::saveText( const AbsolutePath& absPath, const SaveText& text, const AssetTagSet* pTagOverride )
    {
        // 덮어쓰기 층을 얹어 읽은 사본을 원본 자리에 쓰면 층 값이 원본에 박힌다 - 고칠 자리는 층 파일이다.
        if ( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers().empty() == false )
        {
            const AssetPaths* pPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
            const string      id     = pPaths != nullptr ? pPaths->toAssetID( absPath ) : string{};
            if ( id.empty() == false && engine::EngineScopeUtil::getSubsystem<AssetComposition>().isLayered( id ) )
            {
                SW_LOG_ERROR_ID( "AssetLayer.SaveWouldBake", "'%#' was read with an asset layer over it - not saved, the layer's values would be written into the original (edit the layer file instead)", id );
                return false;
            }
        }
        string sourceText;
        switch ( FileUtil::readOptionalTextFile( absPath, sourceText ) )
        {
            case ReadResult::Read:
            {
                break;
            }
            case ReadResult::Missing:
            {
                return engine::EngineScopeUtil::getSubsystem<AssetComposition>().writeAssetText( absPath, text.getText() ); // 새 파일은 새 GUID 의 `.meta` 를 받는다
            }
            case ReadResult::Invalid:
            {
                // 있는 파일을 읽지 못했다(잠김 · 디스크). 없는 파일처럼 쓰면 그 파일의 조건이 사라진다.
                SW_LOG_ERROR_ID( "AssetSave.SourceNotRead", "'%#' could not be read - not saved, its conditions would be lost", string{ absPath.str() }.c_str() );
                return false;
            }
        }
        string            restoredText;
        const AssetTags&  engineTags = engine::EngineScopeUtil::getSubsystem<AssetTags>();
        const AssetTagSet tags       = pTagOverride != nullptr ? engineTags.captureWith( *pTagOverride ) : engineTags.capture();
        if ( restoreConditions( text, sourceText, absPath.str(), tags, restoredText ) == false )
            return false;
        return engine::EngineScopeUtil::getSubsystem<AssetComposition>().writeAssetText( absPath, restoredText );
    }

    expected<void> AssetComposer::validateDeltaReadsBack( const string& deltaText, const string_view fullText, const string_view baseID, const AssetRereadFunction& reread )
    {
        if ( reread.isBound() == false || string_view{ reread( deltaText ) } == fullText )
            return {};
        return unexpected( Error{ Error::Type::Unsupported, "the difference from base does not read back the same (a value the base writes cannot be reset to the default by a variant)", baseID } );
    }

    expected<void> AssetComposer::makeCheckedDelta( const string_view fullText, const string_view parentFullText, const DataInheritanceSchema& schema, const string_view baseID, const AssetRereadFunction& reread,
                                                    string& outDeltaText )
    {
        if ( DataInheritance::tryMakeDelta( fullText, parentFullText, schema, baseID, outDeltaText ) )
            return validateDeltaReadsBack( outDeltaText, fullText, baseID, reread );
        return unexpected( Error{ Error::Type::InvalidArgument, "the difference from base could not be made (see the log)", baseID } );
    }

    bool AssetComposer::saveDelta( const AbsolutePath& absPath, const string_view fullText, const string_view parentFullText, const DataInheritanceSchema& schema, const string_view baseID, const AssetRereadFunction& reread )
    {
        string               deltaText;
        const expected<void> delta = makeCheckedDelta( fullText, parentFullText, schema, baseID, reread, deltaText );
        if ( delta.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetSave.DeltaNotSaved", "'%#': %# - not saved", string{ absPath.str() }.c_str(), delta.error() );
            return false;
        }
        if ( saveText( absPath, SaveText::makeWithComplete( deltaText, fullText ) ) ) // 차이는 부모와 같은 칸을 뺐다 — 펼친 글이 빼지 않은 짝이다
            return true;
        SW_LOG_ERROR_ID( "AssetSave.WriteFailed", "'%#' could not be written", string{ absPath.str() }.c_str() );
        return false;
    }
} // namespace sw

#include "AssetComposer.cpp.gen.inl"
