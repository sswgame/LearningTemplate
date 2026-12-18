#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorTransformCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"

namespace sw::editor
{
    namespace
    {
        struct EditorTransformCommandsInternal
        {
            /** @brief 컴포넌트 프리셋 파일의 접미사입니다. */
            static constexpr string_view kPresetSuffix = ".preset.xml";

            static float32 getAxisValue( const float3& position, CoordinateAxis axis )
            {
                if ( axis == CoordinateAxis::X )
                    return position._x;
                if ( axis == CoordinateAxis::Y )
                    return position._y;
                return position._z;
            }

            static void setAxisValue( float3& position, CoordinateAxis axis, float32 value )
            {
                if ( axis == CoordinateAxis::X )
                    position._x = value;
                else if ( axis == CoordinateAxis::Y )
                    position._y = value;
                else
                    position._z = value;
            }

            struct AlignSortLess
            {
                CoordinateAxis _axis{ CoordinateAxis::X };

                bool operator()( const GameObject* pLeft, const GameObject* pRight ) const
                {
                    if ( pLeft == nullptr || pRight == nullptr )
                        return false;
                    const SceneComponent* pLeftSc   = pLeft->getPrimarySceneComponent();
                    const SceneComponent* pRightSc  = pRight->getPrimarySceneComponent();
                    const float3          positionA = pLeftSc != nullptr ? pLeftSc->getWorldPosition() : float3{};
                    const float3          positionB = pRightSc != nullptr ? pRightSc->getWorldPosition() : float3{};
                    return getAxisValue( positionA, _axis ) < getAxisValue( positionB, _axis );
                }
            };

            /**
             * @brief 오브젝트를 월드 축 `axis` 의 값이 `targetValue` 가 되도록 옮기고 되돌리기 기록을 남깁니다. 정렬과 분배가 함께 씁니다.
             * @details 월드 위치를 바꿔 쓴다(`setWorldPosition`). 월드 차이만큼 로컬 위치를 옮기면 부모에 회전이나 크기가 있을 때 틀린다.
             *          주 씬 컴포넌트가 없으면 아무것도 하지 않습니다.
             */
            static void moveAlongWorldAxis( GameObject* pGo, CoordinateAxis axis, float32 targetValue, string_view actionName )
            {
                EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                SceneComponent*   pSc = pGo->getPrimarySceneComponent();
                if ( pSc == nullptr )
                    return;

                const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pGo );
                float3                         worldPosition  = pSc->getWorldPosition();
                setAxisValue( worldPosition, axis, targetValue );
                pSc->setWorldPosition( worldPosition );

                const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pGo );
                transaction.recordModify( pGo, beforeSnapshot, afterSnapshot, actionName );
            }

            /**
             * @brief 컴포넌트 값 XML 을 @p pComp 에 덮어쓰고 되돌리기 기록을 남깁니다. 붙여넣기와 프리셋이 함께 쓰는 한 경로입니다.
             * @details 클립보드와 프리셋 파일은 같은 형식(XML) 하나다. 두 형식을 두고 하나가 실패하면 다른 것으로 넘어가던 경로는 없앴다.
             *          이름은 값이 아니라 컴포넌트를 식별하는 키이므로 대상의 이름을 유지한다. 언리얼의 속성 붙여넣기도 컴포넌트 이름을 옮기지 않는다.
             */
            [[nodiscard]] static bool applyComponentXML( Component* pComp, string_view xml, string_view actionName )
            {
                EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                const bool        bNothingToApply = pComp == nullptr || pComp->getTypeInfo() == nullptr || xml.empty();
                if ( bNothingToApply )
                    return false;
                GameObject* const              pOwner         = pComp->getOwner();
                const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pOwner );
                const hashed_string            targetName     = pComp->getComponentName();
                if ( pOwner != nullptr )
                    ComponentStableKey::freezeLocalIDs( *pOwner ); // 대상의 지역 id 를 굳혀 둔다 — 베낀 글에는 원본의 id 가 있다
                const uint64 targetLocalID = pComp->getStoredLocalID();
                const bool   bSuccess      = XMLSerializer::deserialize( pComp, *pComp->getTypeInfo(), string{ xml } ).isRead();
                pComp->setComponentName( targetName );
                ComponentStableKey::restoreLocalID( pComp, targetLocalID );
                if ( bSuccess == false )
                    return false;
                // 직렬화기는 값만 쓰므로, 컴포넌트가 그 값으로 다시 맞추도록 알린다. 알리지 않으면 붙여 넣은 위치가 월드 행렬에 반영되지 않아
                // 화면과 기즈모가 옛 위치에 남고, 메시 id 를 붙여 넣어도 옛 메시를 그린다.
                pComp->notifyStateWritten();
                if ( pOwner != nullptr )
                {
                    const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pOwner );
                    transaction.recordModify( pOwner, beforeSnapshot, afterSnapshot, actionName );
                }
                return true;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    bool EditorTransformCommands::pasteComponentValues( Component* pTargetComp, string_view xml )
    {
        return EditorTransformCommandsInternal::applyComponentXML( pTargetComp, xml, "Paste Component Values" );
    }

    bool EditorTransformCommands::pasteCopiedComponentValues( const EditorWorkspaceSubsystem& workspace, Component* pTargetComp )
    {
        return pasteComponentValues( pTargetComp, workspace.getCopiedComponentXML() );
    }

    Component* EditorTransformCommands::pasteComponentAsNew( GameObject* pTargetObject, string_view typeName, string_view xml )
    {
        EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        if ( pTargetObject == nullptr || typeName.empty() )
            return nullptr;

        GameObjectManager* pManager = pTargetObject->getMutableManager();
        if ( pManager == nullptr )
            return nullptr;

        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pTargetObject );

        Component* pNewComp = pManager->addComponentByName( pTargetObject, hashed_string{ typeName } );
        if ( pNewComp != nullptr && pNewComp->getTypeInfo() != nullptr )
        {
            const hashed_string newName  = pNewComp->getComponentName();
            const bool          bSuccess = xml.empty() == false && XMLSerializer::deserialize( pNewComp, *pNewComp->getTypeInfo(), string{ xml } ).isRead();
            pNewComp->setComponentName( newName );              // 새 컴포넌트는 자기 이름(타입 이름)을 쓴다. 원본의 이름을 옮기면 키가 겹친다
            ComponentStableKey::assignFreshLocalID( pNewComp ); // 베낀 글의 지역 id 는 원본의 것이다 — 같은 오브젝트에 두 번 들면 키가 겹친다
            // 읽지 못했어도 기본값이 그 상태다. 어느 쪽이든 컴포넌트가 값을 에셋으로 바꾸게 한다(`EditorSceneCommands::addComponent` 와 같다).
            pNewComp->notifyStateWritten();

            // 이 결과를 버리면 값이 하나도 안 들어간 컴포넌트와 "붙여넣기" 실행 취소 항목만
            // 남아, 쓰는 사람은 왜 비었는지 알 수 없다. 컴포넌트는 이미 붙었으니 되돌리지 않고, 대신 조용히 넘어가지 않는다.
            if ( bSuccess == false )
            {
                SW_LOG_WARNING_ID( "EditorTransformCommands.PasteComponentNewFailed", "Paste Component as New: failed to read the value of %#. An empty component is added.",
                                   string{ typeName }.c_str() );
            }

            const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pTargetObject );
            transaction.recordModify( pTargetObject, beforeSnapshot, afterSnapshot, "Paste Component as New" );
            return pNewComp;
        }
        return nullptr;
    }

    Component* EditorTransformCommands::pasteCopiedComponentAsNew( const EditorWorkspaceSubsystem& workspace, GameObject* pTargetObject )
    {
        return pasteComponentAsNew( pTargetObject, workspace.getCopiedComponentTypeName(), workspace.getCopiedComponentXML() );
    }

    string EditorTransformCommands::makeComponentPresetFileName( const Component* pComp, string_view presetName )
    {
        if ( pComp == nullptr || PathText::isPlainFileName( presetName ) == false )
            return {};
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        fileNameBuilder.appendFormat( "%#_%#%#", pComp->getTypeName().c_str(), presetName, EditorTransformCommandsInternal::kPresetSuffix );
        return string( fileNameBuilder.view() );
    }

    string EditorTransformCommands::getComponentPresetName( const Component* pComp, string_view presetFilePath )
    {
        if ( pComp == nullptr )
            return {};
        const string                             fileName{ PathText::getFileNamePart( presetFilePath ) };
        StringBuilder<constant::buffer::kMax128> prefix;
        prefix.appendFormat( "%#_", pComp->getTypeName().c_str() );
        const bool bNotPresetFileName = StringUtil::startsWith( fileName, prefix.view() ) == false || StringUtil::endsWith( fileName, EditorTransformCommandsInternal::kPresetSuffix, TextCase::IgnoreCase ) == false ||
                                        fileName.size() <= prefix.size() + EditorTransformCommandsInternal::kPresetSuffix.size();
        if ( bNotPresetFileName )
            return {};
        return fileName.substr( prefix.size(), fileName.size() - prefix.size() - EditorTransformCommandsInternal::kPresetSuffix.size() );
    }

    AssetWriteResult EditorTransformCommands::saveComponentPreset( const Component* pComp, string_view presetName )
    {
        if ( PathText::isPlainFileName( presetName ) == false )
        {
            SW_LOG_WARNING_ID( "EditorTransformCommands.PresetNameNotFileName", "Component preset name '%#' must be a file name without a path character", presetName );
            return AssetWriteResult::Refused;
        }
        const DiskPath folder   = EditorGlobalVariableCommands::getComponentPresetFolderPath();
        const string   fileName = makeComponentPresetFileName( pComp, presetName );
        if ( folder.empty() || fileName.empty() )
        {
            SW_LOG_ERROR_ID( "EditorTransformCommands.ComponentPresetPresetFolder", "Component preset '%#': the preset folder of the active game could not be resolved", presetName );
            return AssetWriteResult::Failed;
        }
        return saveComponentPresetTo( pComp, folder.join( fileName ) );
    }

    AssetWriteResult EditorTransformCommands::saveComponentPresetTo( const Component* pComp, const DiskPath& filePath )
    {
        const bool bInvalidPresetSaveArguments = pComp == nullptr || pComp->getTypeInfo() == nullptr || filePath.empty();
        if ( bInvalidPresetSaveArguments )
            return AssetWriteResult::Failed;

        DiskPath fullPath = filePath;
        if ( StringUtil::endsWith( fullPath.str(), EditorTransformCommandsInternal::kPresetSuffix, TextCase::IgnoreCase ) == false )
            fullPath = fullPath.removeExtension().appendSuffix( EditorTransformCommandsInternal::kPresetSuffix );
        // 저장 입구(`saveToFile`)가 빈 직렬화 결과를 거절하고 이유를 남긴다.
        AssetWriter writer;
        return writer.save( fullPath, [pComp]( const AbsolutePath& writable )
        { return XMLSerializer::saveToFile( writable, pComp, *pComp->getTypeInfo() ); } );
    }

    bool EditorTransformCommands::loadComponentPreset( EditorTransaction& /*transaction*/, Component* pComp, const DiskPath& presetFilePath )
    {
        const bool bInvalidPresetLoadArguments = pComp == nullptr || pComp->getTypeInfo() == nullptr || presetFilePath.empty();
        if ( bInvalidPresetLoadArguments )
            return false;

        string xmlData;
        if ( FileUtil::readTextFile( presetFilePath, xmlData ).has_value() == false )
            return false;

        return EditorTransformCommandsInternal::applyComponentXML( pComp, xmlData, "Apply Component Preset" );
    }

    void EditorTransformCommands::snapSelectedToGround()
    {
        // 전역 명령이므로 대상 창의 선택을 쓴다. 미리보기 창이면 그 씬의 오브젝트이고, 기록은 그 창의 스택에 남는다(`EditorTransaction`).
        const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
        if ( pSelection == nullptr )
            return;

        vector<GameObject*> listSel;
        pSelection->getSelectedObjects( listSel );
        snapObjectsToGround( listSel );
    }

    void EditorTransformCommands::snapObjectsToGround( const vector<GameObject*>& listSelected )
    {
        const vector<GameObject*> listObject = EditorSelectionSubsystem::filterTopLevel( listSelected ); // 자식은 부모를 따라 움직인다
        EditorTransaction         transaction{ "Snap to Ground" };                                       // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        if ( listObject.empty() )
            return;

        for ( GameObject* pGo : listObject )
        {
            SceneComponent* pSc = pGo->getPrimarySceneComponent();
            if ( pSc == nullptr )
                continue;

            const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pGo );

            // 월드로 읽고 월드로 쓴다. 크기는 오브젝트의 월드 상자 하나로 측정한다(`GameObject::getWorldBox`). 종류마다 따로 계산하면("메시면 월드
            // 스케일 × 단위 상자") 단위 상자가 아닌 메시(구, 캡슐, 평면)와 키운 콜라이더가 떠 있거나 파묻힌다.
            float3  position     = pSc->getWorldPosition();
            float32 bottomOffset = 0.0f;
            AABB    box{};
            if ( pGo->getWorldBox( box ) )
                bottomOffset = position._y - box._min._y;

            position._y = bottomOffset;
            pSc->setWorldPosition( position );

            const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pGo );
            transaction.recordModify( pGo, beforeSnapshot, afterSnapshot, "Snap to Ground" );
        }
    }

    void EditorTransformCommands::alignSelectedObjects( CoordinateAxis axis, AlignKind type )
    {
        // 전역 명령이므로 대상 창의 선택을 쓴다. 미리보기 창이면 그 씬의 오브젝트이고, 기록은 그 창의 스택에 남는다(`EditorTransaction`).
        const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
        if ( pSelection == nullptr )
            return;

        vector<GameObject*> listSel;
        pSelection->getSelectedObjects( listSel );
        alignObjects( listSel, axis, type );
    }

    void EditorTransformCommands::alignObjects( const vector<GameObject*>& listSelected, CoordinateAxis axis, AlignKind type )
    {
        const vector<GameObject*> listSel = EditorSelectionSubsystem::filterTopLevel( listSelected ); // 자식은 부모를 따라 움직인다
        if ( listSel.size() < 2 )
            return;

        float32 targetAxisValue = 0.0f;
        if ( type == AlignKind::Min )
            targetAxisValue = 1e9f;
        else if ( type == AlignKind::Max )
            targetAxisValue = -1e9f;

        float32 sumValue   = 0.0f;
        uint32  validCount = 0;

        for ( GameObject* pGo : listSel )
        {
            if ( pGo->getPrimarySceneComponent() == nullptr )
                continue;

            const float32 axisValue = EditorTransformCommandsInternal::getAxisValue( pGo->getPrimarySceneComponent()->getWorldPosition(), axis );

            if ( type == AlignKind::Min )
                targetAxisValue = MathUtil::min( targetAxisValue, axisValue );
            else if ( type == AlignKind::Max )
                targetAxisValue = MathUtil::max( targetAxisValue, axisValue );

            sumValue += axisValue;
            validCount++;
        }

        if ( validCount == 0 )
            return;

        if ( type == AlignKind::Center )
            targetAxisValue = sumValue / static_cast<float32>( validCount );

        const EditorTransaction group( "Align Objects" );
        for ( GameObject* pGo : listSel )
        {
            EditorTransformCommandsInternal::moveAlongWorldAxis( pGo, axis, targetAxisValue, "Align Objects" );
        }
    }

    void EditorTransformCommands::distributeSelectedObjects( CoordinateAxis axis )
    {
        // 전역 명령이므로 대상 창의 선택을 쓴다. 미리보기 창이면 그 씬의 오브젝트이고, 기록은 그 창의 스택에 남는다(`EditorTransaction`).
        const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
        if ( pSelection == nullptr )
            return;

        vector<GameObject*> listSel;
        pSelection->getSelectedObjects( listSel );
        distributeObjects( std::move( listSel ), axis );
    }

    void EditorTransformCommands::distributeObjects( const vector<GameObject*>& listSelected, CoordinateAxis axis )
    {
        vector<GameObject*> listSel = EditorSelectionSubsystem::filterTopLevel( listSelected ); // 자식은 부모를 따라 움직인다
        // 주 SceneComponent 가 없는 오브젝트는 분배 대상에서 뺀다(front/back 역참조 보호).
        VectorUtil::removeIf( listSel, []( const GameObject* pGo )
        { return pGo->getPrimarySceneComponent() == nullptr; } );
        if ( listSel.size() < 3 )
            return;

        EditorTransformCommandsInternal::AlignSortLess sortLess{};
        sortLess._axis = axis;
        VectorUtil::sort( listSel, sortLess );

        const float3 firstPosition = listSel.front()->getPrimarySceneComponent()->getWorldPosition();
        const float3 lastPosition  = listSel.back()->getPrimarySceneComponent()->getWorldPosition();

        const float32 minValue = EditorTransformCommandsInternal::getAxisValue( firstPosition, axis );
        const float32 maxValue = EditorTransformCommandsInternal::getAxisValue( lastPosition, axis );
        const float32 step     = ( maxValue - minValue ) / static_cast<float32>( listSel.size() - 1 );

        const EditorTransaction group( "Distribute Objects" );
        for ( size_t index = 0; index < listSel.size(); ++index )
        {
            const float32 targetValue = minValue + step * static_cast<float32>( index );
            EditorTransformCommandsInternal::moveAlongWorldAxis( listSel[index], axis, targetValue, "Distribute Objects" );
        }
    }
} // namespace sw::editor
