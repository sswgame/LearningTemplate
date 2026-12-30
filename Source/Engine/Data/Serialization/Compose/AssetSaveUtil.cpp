#include "pch.h"

#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct AssetSaveUtilInternal
        {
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
                    if ( AssetTags::readTest( node, element, id, test ) == false )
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
                    , _targetIndex{ constant::InvalidIndex::kInt32 }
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
                    int32             bestIndex = constant::InvalidIndex::kInt32;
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
                        if ( DataInheritance::isConditionAttribute( attribute.getName() ) || findWinner( listWhen, attribute.getName() ) != static_cast<uint32>( index ) )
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
        };
    } // namespace

    bool AssetSaveUtil::restoreConditions( const SaveText& text, string_view sourceText, string_view id, const AssetTagSet& tags, string& outText )
    {
        using Internal              = AssetSaveUtilInternal;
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
        const bool    bDelta = savedDoc.getRoot().getAttributeText( AssetXMLFormat::kBaseAttribute ).empty() == false;
        const XMLNode root   = outDoc.appendRoot( savedDoc.getRoot().getName() );
        if ( Internal::writeRestored( sourceDoc.getRoot(), savedDoc.getRoot(), completeDoc.getRoot(), root, id, tags, bDelta ) == false )
            return false;
        outText = outDoc.saveToString();
        return true;
    }

    bool AssetSaveUtil::saveText( const AbsolutePath& absPath, const SaveText& text, const AssetTagSet* pTagOverride )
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
                return engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().writeAssetText( absPath, text.getText() ); // 새 파일은 새 GUID 의 `.meta` 를 받는다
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
        return engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().writeAssetText( absPath, restoredText );
    }

    expected<void> AssetSaveUtil::validateDeltaReadsBack( const string& deltaText, const string_view fullText, const string_view baseID, const AssetRereadFunction& reread )
    {
        if ( reread.isBound() == false || string_view{ reread( deltaText ) } == fullText )
            return {};
        return unexpected( Error{ Error::Type::Unsupported, "the difference from base does not read back the same (a value the base writes cannot be reset to the default by a variant)", baseID } );
    }

    expected<void> AssetSaveUtil::makeCheckedDelta( const string_view fullText, const string_view parentFullText, const DataInheritanceSchema& schema, const string_view baseID, const AssetRereadFunction& reread,
                                                    string& outDeltaText )
    {
        if ( DataInheritance::tryMakeDelta( fullText, parentFullText, schema, baseID, outDeltaText ) )
            return validateDeltaReadsBack( outDeltaText, fullText, baseID, reread );
        return unexpected( Error{ Error::Type::InvalidArgument, "the difference from base could not be made (see the log)", baseID } );
    }

    bool AssetSaveUtil::saveDelta( const AbsolutePath& absPath, const string_view fullText, const string_view parentFullText, const DataInheritanceSchema& schema, const string_view baseID, const AssetRereadFunction& reread )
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
