#include "pch.h"

#include "Editor/Common/Commands/Asset/RigSaveParams.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 편집용 인스턴스(`RigSaveParams::bindEditInstance`)의 소켓 해석입니다 — 소켓 대상은 리그 창이 고치지 않으므로 다른 유닛의 것처럼 넘겨 소켓 표 없이 노드만 묶는다. */
        class RigEditSocketResolver final : public IRigSocketResolver
        {
        public:
            RigSocketLookup findSocket( const hashed_string& /*socketName*/, hashed_string& /*outParentBone*/, BoneTransform& /*outLocal*/ ) const override
            {
                return RigSocketLookup::OtherUnit;
            }
        };

        struct RigSaveParamsInternal
        {
            /**
             * @brief 노드 종류 하나의 새 노드 틀입니다 — 그 종류가 요구하는 칸만 적은 `<item>` 원소이고, 값의 자리 표시를 고른 본 · 대상으로 푼다(`RigSaveParams::makeNodeXML`).
             * @details 자리 표시는 `{bone}`(고른 본) · `{bone1}`(부모) · `{bone2}`(조부모) · `{bone3}` · `{target}` 이다. 사슬은 뿌리부터 적는다(노드가 조상 차례를 본다).
             *          같은 자리 표시가 그 칸을 본 · 대상 고르기 칸으로 그릴지도 정한다(`RigSaveParams::collectNodeAttributes`).
             *          필수 칸의 정본은 `RigNodeParams.h` 와 노드의 `parse` 다 — 틀이 어긋나면 `RigFileRewriteTest.EveryNodeTypeTemplateLoads` 가 진다.
             *          언리얼 Control Rig 는 새 노드의 핀 기본값을 노드 구조체가 들지만 여기 필수 칸은 본 이름이라 기본값이 없다(유니티 Animation Rigging 의 "Auto Setup from Tip" 자리).
             */
            struct NodeTemplate
            {
                string_view _type;
                string_view _xml;
            };

            static constexpr const utf8* kRootElement          = "RigAsset";
            static constexpr string_view kTargetPlaceholder    = "{target}";
            static constexpr string_view kArrBonePlaceholder[] = { "{bone}", "{bone1}", "{bone2}", "{bone3}" };

            // `Jiggle` 은 틀이 없다 — 묶음 이름(`group`)이 몸 프로필의 것이라 리그 창이 고를 수 없다(`RigJiggleNode::validateGroups`).
            static constexpr NodeTemplate kArrNodeTemplate[] = {
                {        "TwoBoneIK",                                                                                                             R"(<item root="{bone2}" mid="{bone1}" end="{bone}" target="{target}" />)"},
                {      "FABRIKChain",                                                                        R"(<item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item>)"},
                {         "CCDChain",                                                                        R"(<item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item>)"},
                {              "Aim",                                                                                                                                         R"(<item bone="{bone}" target="{target}" />)"},
                {    "FootPlacement",                                                                                    R"(<item pelvis="{bone3}"><feet><item root="{bone2}" mid="{bone1}" end="{bone}" /></feet></item>)"},
                {    "StrideWarping",                              R"(<item pelvis="{bone3}" min_scale="0.5" max_scale="1.5" max_pelvis_drop="0.2"><feet><item root="{bone2}" mid="{bone1}" end="{bone}" /></feet></item>)"},
                {       "FullBodyIK", R"(<item pelvis="{bone3}" max_pelvis_offset="0.2"><chains><item target="{target}"><bones><item>{bone2}</item><item>{bone1}</item><item>{bone}</item></bones></item></chains></item>)"},
                {    "CopyTransform",                                                                                                                                         R"(<item bone="{bone}" target="{target}" />)"},
                {         "Position",                                                                                                                                         R"(<item bone="{bone}" target="{target}" />)"},
                {         "Rotation",                                                                                                                                         R"(<item bone="{bone}" target="{target}" />)"},
                {     "ParentSwitch",                                                                                                              R"(<item bone="{bone}"><parents><item>{target}</item></parents></item>)"},
                {         "Distance",                                                                                                                                 R"(<item bone="{bone}" target="{target}" max="1" />)"},
                {    "LimitRotation",                                                                                                          R"(<item bone="{bone}" min_degrees="-45,-45,-45" max_degrees="45,45,45" />)"},
                {"TwistDistribution",                                                                                                 R"(<item source="{bone}"><bones><item bone="{bone1}" weight="0.5" /></bones></item>)"},
                {        "ScaleBone",                                                                                                                                             R"(<item bone="{bone}" scale="1,1,1" />)"},
                {      "SpringChain",                                                                                                              R"(<item><bones><item>{bone1}</item><item>{bone}</item></bones></item>)"},
                {       "PoseDriver",                                                                                                R"(<item driver="{bone}"><poses><item name="Pose" rotation="0,0,0" /></poses></item>)"},
            };

            /** @brief 종류 @p type 의 틀입니다. 없으면 nullptr 입니다. */
            static const NodeTemplate* findNodeTemplate( const hashed_string& type )
            {
                for ( const NodeTemplate& row : kArrNodeTemplate )
                {
                    if ( hashed_string( row._type ) == type )
                        return &row;
                }
                return nullptr;
            }

            /** @brief 틀의 값 @p value 가 본 자리 표시면 그 조상 깊이(0 = 고른 본)입니다. 아니면 값이 없습니다. */
            static optional<size_t> findBoneDepth( string_view value )
            {
                for ( size_t depth = 0; depth < SW_COUNT_OF( kArrBonePlaceholder ); ++depth )
                {
                    if ( value == kArrBonePlaceholder[depth] )
                        return depth;
                }
                return nullopt;
            }

            /** @brief 틀의 값 @p value 의 자리 표시를 @p params 의 본 · 대상 이름으로 풉니다. 자리 표시가 아니면 그대로입니다. */
            static expected<string> resolveTemplateValue( string_view value, const RigNodeTemplateParams& params )
            {
                if ( value == kTargetPlaceholder )
                {
                    if ( params._target.empty() )
                        return unexpected( Error{ ErrorKind::InvalidArgument, "this node type needs a target and none is picked", params._type.view() } );
                    return string{ params._target.view() };
                }
                const optional<size_t> depth = findBoneDepth( value );
                if ( depth.has_value() == false )
                    return string{ value };
                if ( *depth >= params._listBone.size() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the picked bone has too few ancestors for this node type", params._type.view() } );
                return string{ params._listBone[*depth].view() };
            }

            /** @brief 틀에서 복사한 원소 @p element 와 그 아래 원소의 속성 값 · 잎 원소 글에 든 자리 표시를 풉니다. */
            static expected<void> fillTemplateElement( const XMLNode& element, const RigNodeTemplateParams& params )
            {
                for ( XMLAttribute attribute = element.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const expected<string> value = resolveTemplateValue( attribute.getValue(), params );
                    if ( value.has_value() == false )
                        return unexpected( value.error() );
                    element.setAttribute( attribute.getName(), string_view{ *value } );
                }
                bool bLeaf = true;
                for ( const XMLNode child : element.children() )
                {
                    if ( child.isElement() == false )
                        continue;
                    bLeaf                       = false;
                    const expected<void> filled = fillTemplateElement( child, params );
                    if ( filled.has_value() == false )
                        return filled;
                }
                const string_view text = element.getText();
                if ( bLeaf == false || text.empty() )
                    return {};
                const expected<string> value = resolveTemplateValue( text, params ); // 이름 목록의 원소(`<bones><item>본</item>`)
                if ( value.has_value() == false )
                    return unexpected( value.error() );
                element.setValue( string_view{ *value } );
                return {};
            }

            /** @brief 틀 원소 @p templateRoot 의 속성 @p pKey 가 가리키는 것입니다. 틀이 없거나 틀에 없는 칸은 글입니다. */
            static RigNodeAttributeKind findAttributeKind( const XMLNode& templateRoot, const utf8* pKey )
            {
                const string_view value = templateRoot.isValid() ? templateRoot.getAttributeText( pKey ) : string_view{};
                if ( value == kTargetPlaceholder )
                    return RigNodeAttributeKind::Target;
                return findBoneDepth( value ).has_value() ? RigNodeAttributeKind::Bone : RigNodeAttributeKind::Text;
            }

            /** @brief 디스크의 글을 쓰는 되돌리기 절차 하나입니다(되돌리기 · 다시 하기가 그 글을 다시 쓰고 리그를 바로 다시 읽힌다 — `applyWrittenRig`). */
            static void writeRigText( const UndoAssetRef& rig, const string& expectedText, const string& text )
            {
                // 리그는 정체성으로 들었다 — 기록 뒤에 옮겼으면 새 자리에 쓰고, 지웠으면 쓰지 않는다(옛 자리에 되살리면 GUID 가 두 벌이다).
                const optional<string>   rigPath   = rig.resolve();
                const optional<DiskPath> writePath = rigPath.has_value() ? EditorPaths::getAssetPaths().findLooseFile( *rigPath ) : nullopt;
                if ( writePath.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "RigDebugPanel.RigFileGone", "Undo/redo did not write the rig '%#' - the file is gone", rig.getText().c_str() );
                    return;
                }
                if ( AssetWriter::replaceText( *writePath, AssetFileExpectation::existingText( expectedText ), text ) == AssetWriteResult::Failed ) // 거절은 문이 이미 알렸다
                    SW_LOG_ERROR_ID( "RigDebugPanel.RigFileCouldNot", "Rig file '%#' could not be written", writePath->c_str() );
                applyWrittenRig( *rigPath );
            }

            /**
             * @brief 쓴 리그 @p rigPath 를 파일 감시를 기다리지 않고 캐시와 그 리그를 쓰는 인스턴스에 반영합니다(`AssetHotReloadSubsystem::applySavedAsset` — 문서 패널의 저장과 같은 길).
             * @details 감시의 사건은 벽시계로 늦게 온다 — 더한 노드가 표에 뜨기 전에 같은 이름으로 또 더하거나, 시나리오가 프레임 수로 기다리다 지는 틈을 없앤다.
             *          쓰지 못한 파일은 내용이 그대로라 다시 읽어도 바뀌지 않는다. 에디터 범위가 없는 실행(단위 테스트)은 감시도 없다.
             */
            static void applyWrittenRig( string_view rigPath )
            {
                AssetHotReloadSubsystem* const pHotReload = editor::findSubsystem<AssetHotReloadSubsystem>();
                if ( pHotReload != nullptr )
                    pHotReload->applySavedAsset( rigPath );
            }

            /**
             * @brief 줄 칸 @p pField 의 속성 이름입니다. 읽기(`RigAsset::parseTarget` · `RigNode::parseCommon`)가 쓰는 PROPERTY(RigNodeParams.h) 하나에서 받는다.
             * @details 목록 이름(targets · nodes)도 읽기와 같은 칸(`RigAssetRootParams`)에서 받는다.
             */
            template <typename TParams, typename TField>
            static string getKey( TField TParams::* pField )
            {
                const TParams params{};
                return XMLFields::getFieldAttributeName( params, params.*pField );
            }

            /**
             * @brief 리그 글을 고쳐 쓸 문서로 읽고 루트를 돌려줍니다. 읽지 못하면 무효 노드입니다.
             * @details 주석을 남기고, 부모(`_base`) · 조건(`_when`)을 펼치지 않은 파일 그대로다 — `XMLReadUtil::parseRoot` 로 읽어 되쓰면 둘 다 파일에서 사라진다.
             */
            static XMLNode parseForEdit( XMLDocument& outDocument, string_view xmlText, string_view sourceLabel )
            {
                return outDocument.parseKeepingComments( xmlText, sourceLabel ) ? outDocument.getRoot( kRootElement ) : XMLNode{};
            }

            /** @brief 변형 루트 @p root 가 부모에서 물려받는 것만 든 리그를 @p outInherited 에 읽습니다. 못 읽으면 false 이고 읽기가 까닭을 남긴다. */
            [[nodiscard]] static bool loadInherited( const XMLNode& root, string_view sourceLabel, RigAsset& outInherited )
            {
                XMLDocument document;
                document.appendRoot( kRootElement ).setAttribute( DataInheritance::kBaseAttribute, root.getAttributeText( DataInheritance::kBaseAttribute ) );
                return outInherited.loadFromDetachedText( document.saveToString(), sourceLabel );
            }

            /** @brief 목록의 자식 @p item 이 이름 칸 @p nameKey 가 @p name 인 줄이면 true 입니다(주석은 줄이 아니다). */
            static bool isNamedItem( const XMLNode& item, const string& nameKey, const hashed_string& name )
            {
                return item.isElement() && hashed_string( string_view{ item.getAttributeText( nameKey.c_str() ) } ) == name;
            }

            /** @brief `isNamedItem` 이면서 값을 적은 줄이면 true 입니다. 물려받은 것을 빼는 `_op="Remove"` 줄은 같은 이름을 다시 더한 줄과 나란히 있을 수 있고 칸이 없다. */
            static bool isNamedValueItem( const XMLNode& item, const string& nameKey, const hashed_string& name )
            {
                return isNamedItem( item, nameKey, name ) && string_view{ item.getAttributeText( DataInheritance::kOpAttribute ) } != DataInheritance::kOpRemove;
            }

            /** @brief @p list 에 이름이 @p name 인 값 줄이 있으면 true 입니다. */
            static bool hasNamedItem( const XMLNode& list, const string& nameKey, const hashed_string& name )
            {
                for ( const XMLNode item : list.children() )
                {
                    if ( isNamedValueItem( item, nameKey, name ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief @p list 에서 이름이 @p name 인 값 줄마다 @p write( 줄, bOverride ) 를 부릅니다. 변형(@p bVariant)인데 줄이 없으면 덮어쓰기 줄을 먼저 더한다.
             * @return 그 이름의 줄이 하나도 없으면 false 입니다.
             */
            template <typename TWrite>
            static bool writeNamedItem( XMLNode list, bool bVariant, const string& nameKey, const hashed_string& name, TWrite&& write )
            {
                const bool bOverride = bVariant && hasNamedItem( list, nameKey, name ) == false; // 물려받은 값을 덮으므로 모든 칸을 적는다
                if ( bOverride )
                    list.appendChild( kXMLItemTag ).setAttribute( nameKey.c_str(), name.view() ); // 물려받은 줄을 고친다 — 덮어쓰기 줄
                bool bFound = false;
                for ( XMLNode item : list.children() )
                {
                    if ( isNamedValueItem( item, nameKey, name ) == false )
                        continue;
                    bFound = true;
                    write( item, bOverride );
                }
                return bFound;
            }

            /** @brief @p list 에서 이름이 @p name 인 줄을 모두(`_op="Remove"` 줄도) 서브트리째 뺍니다. 그 이름의 줄이 파일에 없으면 false 입니다. */
            static bool removeNamedItems( const XMLNode& list, const string& nameKey, const hashed_string& name )
            {
                vector<XMLNode> listItem; // 지운 노드에서는 다음 형제로 갈 수 없다 — 먼저 모은다
                for ( const XMLNode item : list.children() )
                {
                    if ( isNamedItem( item, nameKey, name ) )
                        listItem.push_back( item );
                }
                for ( const XMLNode& item : listItem )
                {
                    (void)list.removeChild( item );
                }
                return listItem.empty() == false;
            }
        };
    } // namespace

    bool RigSaveParams::rewriteRigXML( string_view xmlText, string_view sourceLabel, const RigSaveParams& saveParams, string& outXMLText )
    {
        XMLDocument   document;
        const XMLNode root = RigSaveParamsInternal::parseForEdit( document, xmlText, sourceLabel );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "RigFileRewrite.RigMalformedXMLRig", "Rig '%#': malformed XML, rig settings not saved", sourceLabel );
            return false;
        }
        // 변형(`_base`) 파일은 고친 대상 · 노드를 이름 열쇠의 덮어쓰기 줄로 더한다 — 물려받은 줄은 파일에 없고, 펼친 한 벌을 쓰면 부모가 끊긴다.
        const bool               bVariant = DataInheritance::findBasePath( xmlText ).empty() == false;
        const RigAssetRootParams rootShape{};
        XMLNode                  nodes = XMLFields::findFieldChild( root, rootShape, rootShape._listNode );
        if ( nodes.isValid() == false && bVariant )
            nodes = XMLFields::appendFieldChild( root, rootShape, rootShape._listNode );
        if ( nodes.isValid() == false )
        {
            SW_LOG_ERROR_ID( "RigFileRewrite.RigNoNodesRig", "Rig '%#': no 'nodes', rig settings not saved", sourceLabel );
            return false;
        }
        // 노드 저작 — 빼기 → 칸 고치기 → 더하기 차례다(뺀 이름으로 새 노드를 더할 수 있다).
        const string nodeNameKey = RigSaveParamsInternal::getKey( &RigNodeCommonParams::_name );
        RigAsset     inherited; // 변형에서 뺄 때만 채운다
        const bool   bNeedsInherited = bVariant && saveParams._listRemovedNode.empty() == false;
        if ( bNeedsInherited && RigSaveParamsInternal::loadInherited( root, sourceLabel, inherited ) == false )
            return false;
        for ( const hashed_string& name : saveParams._listRemovedNode )
        {
            const bool bRemoved = RigSaveParamsInternal::removeNamedItems( nodes, nodeNameKey, name );
            if ( VectorUtil::findBy<&RigNode::getName>( inherited.getNodes(), name ) != nullptr )
            {
                // 물려받은 노드는 줄을 빼도 남는다 — `_op="Remove"` 줄을 적는다. 상속은 줄을 차례로 얹으므로 같은 이름을 다시 더하는 줄보다 앞이어야 한다.
                const XMLNode removal = nodes.appendChild( kXMLItemTag );
                removal.setAttribute( nodeNameKey.c_str(), name.view() );
                removal.setAttribute( DataInheritance::kOpAttribute, DataInheritance::kOpRemove );
            }
            else if ( bRemoved == false )
            {
                SW_LOG_ERROR_ID( "RigFileRewrite.RemovedNodeNotInFile", "리그 '%#': 노드 '%#' 가 파일에 없어 빼지 못했다", sourceLabel, name.c_str() );
                return false;
            }
        }
        for ( const RigNodeAttributeSaveParams& params : saveParams._listNodeAttribute )
        {
            const bool bFound = RigSaveParamsInternal::writeNamedItem( nodes, bVariant, nodeNameKey, params._name, [&params]( XMLNode& node, bool /*bOverride*/ )
            { node.setAttribute( params._key.c_str(), string_view{ params._value } ); } );
            if ( bFound == false )
            {
                SW_LOG_ERROR_ID( "RigFileRewrite.AttributeNodeNotInFile", "리그 '%#': 노드 '%#' 가 파일에 없어 '%#' 칸을 저장하지 못했다", sourceLabel, params._name.c_str(), params._key );
                return false;
            }
        }
        for ( const string& itemXML : saveParams._listAddedNode )
        {
            XMLDocument itemDocument;
            if ( itemDocument.parse( itemXML, sourceLabel ) == false || itemDocument.getRoot().isNamed( kXMLItemTag ) == false )
            {
                SW_LOG_ERROR_ID( "RigFileRewrite.AddedNodeMalformed", "리그 '%#': 더할 노드가 <item> 원소 하나가 아니라 더하지 못했다", sourceLabel );
                return false;
            }
            (void)nodes.appendClone( itemDocument.getRoot() );
        }

        XMLNode    targets            = XMLFields::findFieldChild( root, rootShape, rootShape._listTarget );
        const bool bVariantHasTargets = bVariant && saveParams._listTarget.empty() == false;
        if ( targets.isValid() == false && bVariantHasTargets )
            targets = XMLFields::appendFieldChild( root, rootShape, rootShape._listTarget );
        for ( const RigTargetSaveParams& params : saveParams._listTarget )
        {
            const bool bFound = RigSaveParamsInternal::writeNamedItem( targets, bVariant, RigSaveParamsInternal::getKey( &RigTargetDef::_name ), params._name,
                                                                       [&params]( XMLNode& target, bool bOverride )
            {
                const string translationKey = RigSaveParamsInternal::getKey( &RigTargetParams::_translation );
                const string rotationKey    = RigSaveParamsInternal::getKey( &RigTargetParams::_rotation );
                // 읽기(`XMLReadUtil::readAttribute` 의 float3 · quaternion)와 같은 배치로 쓴다. 회전은 도 단위 [피치, 요, 롤].
                const float3 degrees           = params._rotation.getEulerAngles() * MathUtil::kRadianToDegree;
                const bool   bHasTranslation   = params._translation.getLengthSquared() > 0.0f;
                const bool   bHasRotation      = degrees.getLengthSquared() > 0.0f;
                const bool   bWriteTranslation = bHasTranslation || bOverride || target.findAttribute( translationKey.c_str() ) != nullptr;
                const bool   bWriteRotation    = bHasRotation || bOverride || target.findAttribute( rotationKey.c_str() ) != nullptr;
                if ( bWriteTranslation )
                    target.setAttribute( translationKey.c_str(), string_view{ XMLReadUtil::makeFloatListText( &params._translation._x, 3 ) } );
                if ( bWriteRotation )
                    target.setAttribute( rotationKey.c_str(), string_view{ XMLReadUtil::makeFloatListText( &degrees._x, 3 ) } );
            } );
            if ( bFound == false )
            {
                SW_LOG_ERROR_ID( "RigFileRewrite.RigTargetNotFile", "Rig '%#': target '%#' is not in the file, rig settings not saved", sourceLabel, params._name.c_str() );
                return false;
            }
        }
        for ( const RigNodeSaveParams& params : saveParams._listNode )
        {
            const bool bFound = RigSaveParamsInternal::writeNamedItem( nodes, bVariant, nodeNameKey, params._name, [&params]( XMLNode& node, bool bOverride )
            {
                const string enabledKey = RigSaveParamsInternal::getKey( &RigNodeCommonParams::_bEnabled );
                node.setAttribute( RigSaveParamsInternal::getKey( &RigNodeCommonParams::_weight ).c_str(), params._weight );
                const bool bWriteEnabled = params._bEnabled == false || bOverride || node.findAttribute( enabledKey.c_str() ) != nullptr;
                if ( bWriteEnabled )
                    node.setAttribute( enabledKey.c_str(), string_view{ params._bEnabled ? "true" : "false" } );
            } );
            if ( bFound == false )
            {
                SW_LOG_ERROR_ID( "RigFileRewrite.RigNodeNotFile", "Rig '%#': node '%#' is not in the file, rig settings not saved", sourceLabel, params._name.c_str() );
                return false;
            }
        }
        const string text = document.saveToString();
        RigAsset     check;
        if ( check.loadFromDetachedText( text, sourceLabel ) == false )
            return false; // 다시 읽기가 이유를 남겼다
        outXMLText = text;
        return true;
    }

    expected<string> RigSaveParams::makeNodeXML( const RigNodeTemplateParams& params )
    {
        using Internal                                = RigSaveParamsInternal;
        const Internal::NodeTemplate* const pTemplate = Internal::findNodeTemplate( params._type );
        if ( pTemplate == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "this node type has no template - write the node in the rig file", params._type.view() } );
        XMLDocument templateDocument;
        if ( templateDocument.parse( pTemplate->_xml, pTemplate->_type ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the node template is malformed XML", pTemplate->_type } );
        // 종류 · 이름을 앞에 둔 새 원소에 틀의 속성과 자식을 옮긴 뒤 자리 표시를 푼다.
        XMLDocument   itemDocument;
        const XMLNode item         = itemDocument.appendRoot( kXMLItemTag );
        const XMLNode templateRoot = templateDocument.getRoot();
        item.setAttribute( Internal::getKey( &RigNodeTypeParams::_type ).c_str(), params._type.view() );
        item.setAttribute( Internal::getKey( &RigNodeCommonParams::_name ).c_str(), params._name.view() );
        for ( XMLAttribute attribute = templateRoot.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            item.setAttribute( attribute.getName(), attribute.getValue() );
        }
        for ( const XMLNode child : templateRoot.children() )
        {
            if ( child.isElement() )
                (void)item.appendClone( child );
        }
        const expected<void> filled = Internal::fillTemplateElement( item, params );
        if ( filled.has_value() == false )
            return unexpected( filled.error() );
        return item.toString();
    }

    bool RigSaveParams::hasNodeTemplate( const hashed_string& type )
    {
        return RigSaveParamsInternal::findNodeTemplate( type ) != nullptr;
    }

    void RigSaveParams::collectNodeAttributes( string_view xmlText, string_view sourceLabel, const hashed_string& nodeName, vector<RigNodeAttribute>& outListAttribute )
    {
        using Internal = RigSaveParamsInternal;
        outListAttribute.clear();
        XMLDocument   document;
        const XMLNode root = Internal::parseForEdit( document, xmlText, sourceLabel );
        if ( root.isValid() == false )
            return;
        const RigAssetRootParams rootShape{};
        const XMLNode            nodes = XMLFields::findFieldChild( root, rootShape, rootShape._listNode );
        if ( nodes.isValid() == false )
            return;
        const string nameKey    = Internal::getKey( &RigNodeCommonParams::_name );
        const string typeKey    = Internal::getKey( &RigNodeTypeParams::_type );
        const string weightKey  = Internal::getKey( &RigNodeCommonParams::_weight );
        const string enabledKey = Internal::getKey( &RigNodeCommonParams::_bEnabled );
        for ( const XMLNode item : nodes.children() )
        {
            if ( Internal::isNamedValueItem( item, nameKey, nodeName ) == false )
                continue;
            // 본 · 대상 칸인지는 그 종류의 틀이 정한다.
            const Internal::NodeTemplate* const pTemplate = Internal::findNodeTemplate( hashed_string( string_view{ item.getAttributeText( typeKey.c_str() ) } ) );
            XMLDocument                         templateDocument;
            const bool                          bTemplateRead = pTemplate != nullptr && templateDocument.parse( pTemplate->_xml, pTemplate->_type );
            const XMLNode                       templateRoot  = bTemplateRead ? templateDocument.getRoot() : XMLNode{};
            for ( XMLAttribute attribute = item.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
            {
                // 이름 · 종류는 노드의 정체성이고 가중치 · 켜짐은 노드 표가 고친다. 밑줄로 시작하는 칸은 상속 표지(`_op` · `_before` · `_after`)다.
                const bool bIdentity = attribute.isNamed( nameKey.c_str() ) || attribute.isNamed( typeKey.c_str() );
                const bool bCommon   = attribute.isNamed( weightKey.c_str() ) || attribute.isNamed( enabledKey.c_str() );
                const bool bHidden   = bIdentity || bCommon || attribute.getName()[0] == '_';
                if ( bHidden )
                    continue;
                RigNodeAttribute& row = outListAttribute.emplace_back();
                row._key              = attribute.getName();
                row._value            = attribute.getValue();
                row._kind             = Internal::findAttributeKind( templateRoot, attribute.getName() );
            }
            return;
        }
    }

    void RigSaveParams::readNodeAttributes( const PoseModifierComponent& modifier, const hashed_string& nodeName, vector<RigNodeAttribute>& outListAttribute )
    {
        outListAttribute.clear();
        const string_view        rigPath  = modifier.getRigPath();
        const optional<DiskPath> readPath = EditorPaths::getAssetPaths().findLooseFile( rigPath );
        string                   text;
        if ( readPath.has_value() == false || FileUtil::readTextFile( *readPath, text ).has_value() == false )
            return;
        collectNodeAttributes( text, rigPath, nodeName, outListAttribute );
    }

    bool RigSaveParams::bindEditInstance( RigInstance& outInstance, const shared_ptr<const RigAsset>& asset, const Skeleton& skeleton, string_view sourceLabel )
    {
        const RigEditSocketResolver sockets{};
        return outInstance.initialize( asset, skeleton, &sockets, sourceLabel );
    }

    bool RigSaveParams::canBindNodes( string_view xmlText, string_view sourceLabel, const Skeleton& skeleton )
    {
        const shared_ptr<RigAsset> asset = make_shared<RigAsset>();
        if ( asset->loadFromDetachedText( xmlText, sourceLabel ) == false )
            return false; // 읽기가 이유를 남겼다
        RigInstance probe;
        return bindEditInstance( probe, asset, skeleton, sourceLabel );
    }

    RigSaveParams RigSaveParams::makeFromNodes( const RigInstance& instance )
    {
        RigSaveParams params;
        for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
        {
            const RigNode& node = instance.getNode( nodeIndex );
            params._listNode.push_back( RigNodeSaveParams{ node.getName(), node.getWeight(), node.isEnabled() } );
        }
        return params;
    }

    string RigSaveParams::writeToRigFile( const PoseModifierComponent& modifier, const RigSaveParams& params, const utf8* pUndoLabel )
    {
        // 노드 저작은 되돌리기로만 물릴 수 있다. 플레이 중의 기록은 Stop 이 버리고, 다시 읽은 리그가 실행 중인 인스턴스를 새로 묶어 저장하지 않은 가중치 · 켜짐도 사라진다.
        const bool bEditsNodes = params._listAddedNode.empty() == false || params._listRemovedNode.empty() == false || params._listNodeAttribute.empty() == false;
        if ( bEditsNodes && EditorPlaySessionSubsystem::validateSceneEdit( "Edit rig nodes" ) == false )
            return string( "The rig was not changed - stop play (or wait for the bake) to add, remove or edit nodes" );
        EditorTransaction        transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        const string_view        rigPath  = modifier.getRigPath();
        const optional<DiskPath> readPath = EditorPaths::getAssetPaths().findLooseFile( rigPath );
        AssetWriter              writer;
        string                   text;
        if ( readPath.has_value() == false || writer.readText( *readPath, text ) == false )
            return string( "The rig file could not be read" );
        string rewritten;
        if ( rewriteRigXML( text, rigPath, params, rewritten ) == false )
            return string( "The rig was not saved - see the log" );
        // 더한 노드 · 고친 칸이 이 유닛의 스켈레톤에 묶이는지 쓰기 전에 본다 — 못 묶는 리그를 쓰면 다시 읽은 뒤 리그 전체가 선다(노드 표도 비어 창에서 되고칠 수 없다).
        const SkeletalMeshComponent* const pUnit        = modifier.getOwner().getComponent<SkeletalMeshComponent>();
        const bool                         bNodesEdited = params._listAddedNode.empty() == false || params._listNodeAttribute.empty() == false;
        const bool                         bProbeBind   = bNodesEdited && pUnit != nullptr;
        if ( bProbeBind && canBindNodes( rewritten, rigPath, pUnit->getSkeleton() ) == false )
            return string( "The rig was not saved - a node does not bind to this skeleton, see the log" );
        const DiskPath& writePath = *readPath;
        if ( writer.writeText( writePath, rewritten ) != AssetWriteResult::Written )
            return string( "The rig file could not be written" );
        if ( pUndoLabel != nullptr )
        {
            const UndoAssetRef rig = UndoAssetRef::capture( rigPath );
            transaction.push( SW_UNDO_STEP( RigSaveParamsInternal::writeRigText, rig, rewritten, text ), SW_UNDO_STEP( RigSaveParamsInternal::writeRigText, rig, text, rewritten ),
                              pUndoLabel );
        }
        SW_LOG_INFO_ID( "RigDebugPanel.RigSettingsSaved", "Rig settings saved to %#", writePath.c_str() );
        RigSaveParamsInternal::applyWrittenRig( rigPath );
        return string( kSavedStatus );
    }
} // namespace sw::editor
