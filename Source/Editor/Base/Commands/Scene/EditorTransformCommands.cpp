#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorTransformCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Diagnostics/EditorGlobalVariableCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorTransformCommandsInternal
        {
            static constexpr float32 kAlignSearchLimit = 1e9f; ///< 최소 · 최대를 찾기 시작하는 값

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
                EditorTransaction transaction;
                SceneComponent*   pSc = pGo->getPrimarySceneComponent();
                if ( pSc == nullptr )
                    return;

                transaction.modify( pGo, actionName, [pSc, axis, targetValue]
                {
                    float3 worldPosition = pSc->getWorldPosition();
                    setAxisValue( worldPosition, axis, targetValue );
                    pSc->setWorldPosition( worldPosition );
                    return true;
                } );
            }

            /**
             * @brief 컴포넌트 값 XML 을 @p pComp 에 덮어쓰고 되돌리기 기록을 남깁니다. 붙여넣기와 프리셋이 함께 쓰는 한 경로입니다.
             * @details 클립보드와 프리셋 파일은 같은 형식(XML) 하나다. 두 형식을 두고 하나가 실패하면 다른 것으로 넘어가던 경로는 없앴다.
             *          이름은 값이 아니라 컴포넌트를 식별하는 키이므로 대상의 이름을 유지한다. 언리얼의 속성 붙여넣기도 컴포넌트 이름을 옮기지 않는다.
             */
            [[nodiscard]] static bool applyComponentXML( Component* pComp, string_view xml, string_view actionName )
            {
                EditorTransaction transaction;
                const bool        bNothingToApply = pComp == nullptr || pComp->getTypeInfo() == nullptr || xml.empty();
                if ( bNothingToApply )
                    return false;
                GameObject& owner = pComp->getOwner();
                return transaction.modify( &owner, actionName, [pComp, &owner, xml]
                {
                    const hashed_string targetName = pComp->getComponentName();
                    ComponentStableKey::freezeLocalIDs( owner ); // 대상의 지역 id 를 굳혀 둔다 — 베낀 글에는 원본의 id 가 있다
                    const uint64 targetLocalID = pComp->getStoredLocalID();
                    const bool   bSuccess      = XMLSerializer::deserialize( pComp, *pComp->getTypeInfo(), string{ xml } ).isRead();
                    pComp->setComponentName( targetName );
                    ComponentStableKey::restoreLocalID( pComp, targetLocalID );
                    if ( bSuccess == false )
                        return false;
                    // 직렬화기는 값만 쓰므로, 컴포넌트가 그 값으로 다시 맞추도록 알린다. 알리지 않으면 붙여 넣은 위치가 월드 행렬에 반영되지 않아
                    // 화면과 기즈모가 옛 위치에 남고, 메시 id 를 붙여 넣어도 옛 메시를 그린다.
                    EditorTransformCommandsInternal::notifyStateWritten( *pComp );
                    return true;
                } );
            }

            /**
             * @brief 리플렉션 값을 직렬화기로 직접 쓴 뒤 부릅니다. 프로퍼티마다 `onPropertyChanged` 를 부르고, 그다음 `onPostLoad` 를 부릅니다(언리얼의
             *        `PostEditChangeProperty`, 유니티의 `OnValidate` 에 해당).
             * @details 에디터에서 컴포넌트 값 붙여넣기, 새로 붙여넣기, 프리셋, 오버라이드 되돌리기, 기본값 되돌리기는 `BinarySerializer`,
             *          `XMLSerializer`, `JSONSerializer` 로 값을 바로 쓰는데, 이 경로는 알림을 부르지 않는다. 이 함수를 빼면 트랜스폼이 더티가 되지 않고
             *          (값은 바뀌었는데 화면에서 움직이지 않는다) 렌더 에셋(메시, 머티리얼, 텍스처)을 다시 찾지 않는다. 상태를 통째로 읽는 경로
             *          (`ObjectStateSerializer`)는 컴포넌트를 새로 만들고 `onPostLoad` 를 부르므로 이 함수가 필요 없다.
             */
            static void notifyStateWritten( Component& self )
            {
                const TypeInfo* pTypeInfo = self.getTypeInfo();
                if ( pTypeInfo != nullptr )
                {
                    pTypeInfo->forEachProperty( [&self]( const PropertyInfo& prop )
                    { self.onPropertyChanged( prop.getPropertyName() ); } );
                }
                self.onPostLoad();
            }
        };
    } // namespace

    bool EditorTransformCommands::pasteCopiedComponentValues( const ObjectClipboardSubsystem& clipboard, Component* pTargetComp )
    {
        return EditorTransformCommandsInternal::applyComponentXML( pTargetComp, clipboard.getCopiedComponentXML(), "Paste Component Values" );
    }

    Component* EditorTransformCommands::pasteCopiedComponentAsNew( const ObjectClipboardSubsystem& clipboard, GameObject* pTargetObject )
    {
        const string_view typeName = clipboard.getCopiedComponentTypeName();
        const string_view xml      = clipboard.getCopiedComponentXML();

        EditorTransaction transaction;
        if ( pTargetObject == nullptr || typeName.empty() )
            return nullptr;

        GameObjectManager* pManager = pTargetObject->getMutableManager();
        if ( pManager == nullptr )
            return nullptr;

        Component* pNewComp = nullptr;
        transaction.modify( pTargetObject, "Paste Component as New", [pManager, pTargetObject, typeName, xml, &pNewComp]
        {
            Component* pAdded = pManager->addComponentByName( pTargetObject, hashed_string{ typeName } );
            if ( pAdded == nullptr || pAdded->getTypeInfo() == nullptr )
                return false;
            const hashed_string newName  = pAdded->getComponentName();
            const bool          bSuccess = xml.empty() == false && XMLSerializer::deserialize( pAdded, *pAdded->getTypeInfo(), string{ xml } ).isRead();
            pAdded->setComponentName( newName );              // 새 컴포넌트는 자기 이름(타입 이름)을 쓴다. 원본의 이름을 옮기면 키가 겹친다
            ComponentStableKey::assignFreshLocalID( pAdded ); // 베낀 글의 지역 id 는 원본의 것이다 — 같은 오브젝트에 두 번 들면 키가 겹친다
            // 읽지 못했어도 기본값이 그 상태다. 어느 쪽이든 컴포넌트가 값을 에셋으로 바꾸게 한다(`EditorSceneCommands::addComponent` 와 같다).
            EditorTransformCommandsInternal::notifyStateWritten( *pAdded );

            // 이 결과를 버리면 값이 하나도 안 들어간 컴포넌트와 "붙여넣기" 실행 취소 항목만
            // 남아, 쓰는 사람은 왜 비었는지 알 수 없다. 컴포넌트는 이미 붙었으니 되돌리지 않고, 대신 조용히 넘어가지 않는다.
            if ( bSuccess == false )
            {
                SW_LOG_WARNING_ID( "EditorTransformCommands.PasteComponentNewFailed", "Paste Component as New: failed to read the value of %#. An empty component is added.",
                                   string{ typeName }.c_str() );
            }
            pNewComp = pAdded;
            return true;
        } );
        return pNewComp;
    }

    string EditorTransformCommands::makeComponentPresetFileName( const Component* pComp, string_view presetName )
    {
        if ( pComp == nullptr || PathUtil::isPlainFileName( presetName ) == false )
            return {};
        StringBuilder<constant::buffer::kMax256> fileNameBuilder;
        fileNameBuilder.appendFormat( "%#_%#%#", pComp->getTypeName().c_str(), presetName, kComponentPresetSuffix );
        return fileNameBuilder.toString();
    }

    string EditorTransformCommands::getComponentPresetName( const Component* pComp, string_view presetFilePath )
    {
        if ( pComp == nullptr )
            return {};
        const string                             fileName{ PathUtil::getFileNamePart( presetFilePath ) };
        StringBuilder<constant::buffer::kMax128> prefix;
        prefix.appendFormat( "%#_", pComp->getTypeName().c_str() );
        const bool bNotPresetFileName = StringUtil::startsWith( fileName, prefix.view() ) == false || StringUtil::endsWith( fileName, kComponentPresetSuffix, TextCase::IgnoreCase ) == false ||
                                        fileName.size() <= prefix.size() + kComponentPresetSuffix.size();
        if ( bNotPresetFileName )
            return {};
        return fileName.substr( prefix.size(), fileName.size() - prefix.size() - kComponentPresetSuffix.size() );
    }

    AssetWriteResult EditorTransformCommands::saveComponentPreset( const Component* pComp, string_view presetName )
    {
        if ( PathUtil::isPlainFileName( presetName ) == false )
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
        if ( StringUtil::endsWith( fullPath.str(), kComponentPresetSuffix, TextCase::IgnoreCase ) == false )
            fullPath = fullPath.removeExtension().appendSuffix( kComponentPresetSuffix );
        // 프리셋은 살아 있는 컴포넌트 위에 읽는다(`applyComponentXML`) — 기본값과 같은 칸을 빼면 그 칸이 대상의 값으로 남으므로 모든 칸을 쓴다.
        AssetWriter writer{ AssetWriteBaseline::None };
        return writer.save( fullPath, [pComp]( const AbsolutePath& writable )
        { return ReflectedXMLFile::saveCompleteText( writable, XMLSerializer::serialize( pComp, *pComp->getTypeInfo() ) ); } );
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
        const vector<GameObject*> listObject = EditorSelectionSubsystem::filterTopLevel( editor::EditorFocusUtil::getFocusedSelectedObjects() ); // 자식은 부모를 따라 움직인다
        EditorTransaction         transaction{ "Snap to Ground" };
        if ( listObject.empty() )
            return;

        for ( GameObject* pGo : listObject )
        {
            SceneComponent* pSc = pGo->getPrimarySceneComponent();
            if ( pSc == nullptr )
                continue;

            // 월드로 읽고 월드로 쓴다. 크기는 오브젝트의 월드 상자 하나로 측정한다(`GameObject::tryGetWorldBox`). 종류마다 따로 계산하면("메시면 월드
            // 스케일 × 단위 상자") 단위 상자가 아닌 메시(구, 캡슐, 평면)와 키운 콜라이더가 떠 있거나 파묻힌다.
            transaction.modify( pGo, "Snap to Ground", [pGo, pSc]
            {
                float3  position     = pSc->getWorldPosition();
                float32 bottomOffset = 0.0f;
                AABB    box{};
                if ( pGo->tryGetWorldBox( box ) )
                    bottomOffset = position._y - box._min._y;
                position._y = bottomOffset;
                pSc->setWorldPosition( position );
                return true;
            } );
        }
    }

    void EditorTransformCommands::alignSelectedObjects( CoordinateAxis axis, AlignType type )
    {
        // 전역 명령이므로 대상 창의 선택을 쓴다(`snapSelectedToGround` 와 같다).
        const vector<GameObject*> listSel = EditorSelectionSubsystem::filterTopLevel( editor::EditorFocusUtil::getFocusedSelectedObjects() ); // 자식은 부모를 따라 움직인다
        if ( listSel.size() < 2 )
            return;

        float32 targetAxisValue = 0.0f;
        if ( type == AlignType::Min )
            targetAxisValue = EditorTransformCommandsInternal::kAlignSearchLimit;
        else if ( type == AlignType::Max )
            targetAxisValue = -EditorTransformCommandsInternal::kAlignSearchLimit;

        float32 sumValue   = 0.0f;
        uint32  validCount = 0;

        for ( GameObject* pGo : listSel )
        {
            if ( pGo->getPrimarySceneComponent() == nullptr )
                continue;

            const float32 axisValue = EditorTransformCommandsInternal::getAxisValue( pGo->getPrimarySceneComponent()->getWorldPosition(), axis );

            if ( type == AlignType::Min )
                targetAxisValue = MathUtil::min( targetAxisValue, axisValue );
            else if ( type == AlignType::Max )
                targetAxisValue = MathUtil::max( targetAxisValue, axisValue );

            sumValue += axisValue;
            validCount++;
        }

        if ( validCount == 0 )
            return;

        if ( type == AlignType::Center )
            targetAxisValue = sumValue / static_cast<float32>( validCount );

        const EditorTransaction group( "Align Objects" );
        for ( GameObject* pGo : listSel )
        {
            EditorTransformCommandsInternal::moveAlongWorldAxis( pGo, axis, targetAxisValue, "Align Objects" );
        }
    }

    void EditorTransformCommands::distributeSelectedObjects( CoordinateAxis axis )
    {
        // 전역 명령이므로 대상 창의 선택을 쓴다(`snapSelectedToGround` 와 같다).
        vector<GameObject*> listSel = EditorSelectionSubsystem::filterTopLevel( editor::EditorFocusUtil::getFocusedSelectedObjects() ); // 자식은 부모를 따라 움직인다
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
