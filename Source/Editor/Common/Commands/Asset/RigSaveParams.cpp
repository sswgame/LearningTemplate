#include "pch.h"

#include "Editor/Common/Commands/Asset/RigSaveParams.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"

namespace sw::editor
{
    namespace
    {
        struct RigSaveParamsInternal
        {
            /** @brief 디스크의 글을 쓰는 되돌리기 절차 하나입니다(되돌리기 · 다시 하기가 그 글을 다시 쓴다 — 파일 감시가 리그를 다시 읽는다). */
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

            /** @brief @p list 에 이름 칸 @p nameKey 가 @p name 인 줄이 있으면 true 입니다. */
            static bool hasNamedItem( const XMLNode& list, const string& nameKey, const hashed_string& name )
            {
                for ( const XMLNode item : list.children() )
                {
                    if ( hashed_string( string_view{ item.getAttributeText( nameKey.c_str() ) } ) == name )
                        return true;
                }
                return false;
            }

            /**
             * @brief @p list 에서 이름이 @p name 인 줄마다 @p write( 줄, bOverride ) 를 부릅니다. 변형(@p bVariant)인데 줄이 없으면 덮어쓰기 줄을 먼저 더한다.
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
                    if ( hashed_string( string_view{ item.getAttributeText( nameKey.c_str() ) } ) != name )
                        continue;
                    bFound = true;
                    write( item, bOverride );
                }
                return bFound;
            }
        };
    } // namespace

    bool RigSaveParams::rewriteRigXML( string_view xmlText, string_view sourceLabel, const RigSaveParams& saveParams, string& outXMLText )
    {
        XMLDocument document;
        XMLNode     root;
        if ( XMLReadUtil::parseRoot( document, xmlText, sourceLabel, "RigAsset", root ) != XMLRootStatus::Found )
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
            const bool bFound = RigSaveParamsInternal::writeNamedItem( nodes, bVariant, RigSaveParamsInternal::getKey( &RigNodeCommonParams::_name ), params._name,
                                                                       [&params]( XMLNode& node, bool bOverride )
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
        EditorTransaction        transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        const string_view        rigPath  = modifier.getRigPath();
        const optional<DiskPath> readPath = EditorPaths::getAssetPaths().findLooseFile( rigPath );
        AssetWriter              writer{ AssetWriteBaseline::Captured };
        string                   text;
        if ( readPath.has_value() == false || writer.readText( *readPath, text ) == false )
            return string( "The rig file could not be read" );
        string rewritten;
        if ( rewriteRigXML( text, rigPath, params, rewritten ) == false )
            return string( "The rig was not saved - see the log" );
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
        return string( kSavedStatus );
    }
} // namespace sw::editor
