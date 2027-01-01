#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Cook/DataCatalogKeyTable.h"
#include "Dev/Tools/Validation/PropertyNameSource.h"
#include "Dev/Tools/World/Interface/DevStateText.h"

#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridBuiltinValue.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridCatalogKeyJob.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridFavorites.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridObjectEdit.h"
#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct PropertyGridViewModelInternal
        {
            /** @brief 화면 밖 판정에 더하는 여유(보이는 높이에 대한 비) — 스크롤이 한 프레임에 움직이는 만큼은 미리 채워 빈 줄이 비치지 않게 한다. */
            static constexpr float32 kOffscreenMarginRatio = 0.5f;
            /** @brief 개발 구성 칸을 모으는 카테고리 머리입니다(카테고리 이름은 `PROPERTY( Category )` 처럼 번역하지 않는다). */
            static constexpr const utf8* kDevStateCategory = "Dev State";

            /** @brief 형식 이름이 `AssetRef<T>` 이면 true 입니다. 이름은 함수 안 정적 값이다 — 행마다(에셋 선택 팝업은 에셋마다) intern 표를 찾지 않는다. */
            static bool isAssetRefType( const hashed_string& typeName )
            {
                static const hashed_string s_name{ AssetRefBase::kTypeName };
                return typeName == s_name;
            }

            /** @brief 형식 이름이 `DataPath` 이면 true 입니다(`isAssetRefType` 와 같은 까닭으로 정적 값). */
            static bool isDataPathType( const hashed_string& typeName )
            {
                static const hashed_string s_name{ DataPath::kTypeName };
                return typeName == s_name;
            }

            /**
             * @brief @p listSource 에서 @p keep 이 남기는 줄만 @p outListGroup 에 옮깁니다. 남은 줄이 없는 카테고리는 넣지 않습니다.
             * @details @p pMergedCategory 가 있으면 모든 줄을 그 머리 하나로 모은다(즐겨찾기 구역). @p outListGroup 의 묶음 · 글 저장 공간을 다시 써서
             *          프레임마다 거르는 보기(즐겨찾기 · 바뀐 것만)가 캐시한 묶음 전체를 깊이 복사하지 않는다.
             */
            template <typename TKeep>
            static void filterGroups( const vector<PropertyGridGroup>& listSource, const utf8* pMergedCategory, vector<PropertyGridGroup>& outListGroup, TKeep&& keep )
            {
                size_t             groupCount = 0;
                PropertyGridGroup* pGroup     = nullptr;
                for ( const PropertyGridGroup& source : listSource )
                {
                    if ( pMergedCategory == nullptr )
                        pGroup = nullptr;
                    for ( const PropertyGridItem& item : source._listItem )
                    {
                        if ( keep( item ) == false )
                            continue;
                        if ( pGroup == nullptr )
                        {
                            if ( groupCount == outListGroup.size() )
                                outListGroup.emplace_back();
                            pGroup = &outListGroup[groupCount++];
                            pGroup->_category.assign( pMergedCategory != nullptr ? pMergedCategory : source._category.c_str() );
                            pGroup->_listItem.clear();
                        }
                        pGroup->_listItem.push_back( item );
                    }
                }
                outListGroup.resize( groupCount );
            }

            /** @brief 대상 범위의 씬입니다. 미리보기 범위는 지금 겨눈 미리보기 선택의 씬이고, 겨눈 창이 미리보기가 아니면 없습니다. */
            static Scene* findScene( EditorPropertyGridScope scope )
            {
                if ( scope == EditorPropertyGridScope::None )
                    return nullptr;
                if ( scope == EditorPropertyGridScope::MainScene )
                    return editor::EditorSceneUtil::getActiveScene();
                const EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::getFocusedSelection();
                return pSelection != nullptr && pSelection->isPreviewScope() ? pSelection->getScene() : nullptr;
            }

            /** @brief 게임 단계에서 다시 찾은 씬 대상입니다 — 주인 오브젝트, 컴포넌트(오브젝트 자신이면 nullptr), 인스턴스와 타입. */
            struct SceneTarget
            {
                GameObject*     _pObject{ nullptr };
                Component*      _pComponent{ nullptr };
                void*           _pInstance{ nullptr };
                const TypeInfo* _pType{ nullptr };

                /** @brief 인스턴스와 타입이 함께 있으면 true 입니다. */
                bool hasInstance() const { return _pInstance != nullptr && _pType != nullptr; }
            };

            /** @brief @p scope 씬의 오브젝트 @p objectID 의 컴포넌트 @p componentID(0 이면 오브젝트 자신)를 찾습니다. 그 사이 사라졌거나 지우는 중이면 false 입니다. */
            static bool tryResolveSceneTarget( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, SceneTarget& outTarget )
            {
                GameObject* pObject = editor::EditorSceneUtil::findObjectInScene( findScene( scope ), objectID );
                if ( pObject == nullptr )
                    return false;
                Component* pComponent = componentID != 0 ? pObject->findComponentByID( componentID ) : nullptr;
                if ( componentID != 0 && pComponent == nullptr )
                    return false;
                outTarget._pObject    = pObject;
                outTarget._pComponent = pComponent;
                outTarget._pInstance  = pComponent != nullptr ? static_cast<void*>( pComponent ) : static_cast<void*>( pObject );
                outTarget._pType      = pComponent != nullptr ? pComponent->getTypeInfo() : pObject->getTypeInfo();
                return outTarget._pType != nullptr;
            }

            /** @brief 다중 선택의 나머지 대상 하나를 다시 찾습니다. 그 사이 오브젝트가 사라졌으면 `_pObject` 가, 컴포넌트만 없으면 `_pInstance` 가 nullptr 입니다. */
            static SceneTarget findOtherTarget( const PropertyEditTarget& other, const optional<SceneKey>& sceneKey )
            {
                SceneTarget target;
                target._pObject = other.findObject( sceneKey );
                if ( target._pObject != nullptr )
                    target._pInstance = other.findInstance( *target._pObject, target._pComponent, target._pType );
                return target;
            }

            /** @brief 경로 칸 @p prop(인스턴스 @p pInstance)이 @p path 를 받으면 true 입니다 — `AssetRef<T>` 는 대상 종류(언리얼 `TSoftObjectPtr<T>`), 그 밖의 경로 칸은 `FileFilter`. */
            static bool isAssetPathAccepted( const PropertyInfo& prop, const void* pInstance, string_view path )
            {
                if ( isAssetRefType( prop._typeName ) == false )
                    return PropertyGridLayout::matchesFileFilter( prop._metadata->getEditor()._fileFilter, path );
                const AssetRefBase* pRef = prop.getValuePointer<AssetRefBase>( pInstance );
                return pRef != nullptr && AssetRefBase::isPathOfTarget( path, pRef->getTargetType() );
            }

            /** @brief 컴포넌트의 기본값 인스턴스입니다 — 프리팹 인스턴스면 프리팹 원형의 같은 컴포넌트, 아니면 그 타입의 기본 인스턴스(CDO). 만들 수 없으면 nullptr 입니다. */
            static const Component* findDefaultComponent( const Component& component )
            {
                EditorDefaultObjectSubsystem& defaultObjects = editor::EditorSubsystem::getSubsystem<EditorDefaultObjectSubsystem>();
                const Component*              pPrefabDefault = defaultObjects.loadPrefabDefault( component, editor::EditorSceneUtil::findPrefabPath( &component.getOwner() ) );
                if ( pPrefabDefault != nullptr )
                    return pPrefabDefault;
                const TypeInfo* pType = component.getTypeInfo();
                return pType != nullptr ? defaultObjects.getOrCreateDefault( *pType ) : nullptr;
            }

            /** @brief 대상 하나에 요청을 적용하고, 썼으면 깊이 0 프로퍼티로 알립니다. 기본값 되돌리기는 대상마다 제 원형을 읽는다(언리얼 다중 선택의 Reset to Default 와 같다). */
            static PropertyEditResult applyToTarget( const PropertyEditRequest& request, const SceneTarget& target )
            {
                const bool               bNeedsDefault = request._type == PropertyEditType::ResetToDefault && target._pComponent != nullptr;
                const Component*         pDefault      = bNeedsDefault ? findDefaultComponent( *target._pComponent ) : nullptr;
                const PropertyEditResult result        = request.applyTo( MutableObjectAddress{ target._pInstance }, *target._pType, PropertyGridViewModel::getTypeRegistry(), ObjectAddress{ pDefault } );
                if ( result == PropertyEditResult::Applied )
                    PropertyEditTarget::notifyEdited( *target._pObject, target._pComponent, PropertyName::fromData( request._path._root ) );
                return result;
            }

            /**
             * @brief 씬 대상 편집 하나를 적용합니다(게임 단계) — 대상을 id 로 다시 찾고, 경로를 풀어 쓰고, 모델의 쓰기 길대로 알린다(깊이 0 프로퍼티로).
             * @details 다중 선택은 같은 요청(경로)을 대상마다 적용한다 — 고른 값 자리만 바뀐다(`PropertyEditRequest`). 되돌리기 구간은 대상마다의 깊이 0 값 글이라 한 단계다.
             *          그 사이 사라진 대상은 조용히 건너뛰고, 주 대상에서 풀리지 않는 경로는 오류, 나머지 대상에 적용하지 못한 것(짧은 배열 · 없는 키)은 요청마다 경고 한 번으로 남긴다.
             *          길은 `routeSceneEdit` 가 고른다. 기록은 편집 구간(`PropertyEditTransactionSet::Transaction::commit`)이 `Record` 일 때만 남기므로, 베이크 잠금(`Refused`)에서 쓰면 기록 없는 편집이 된다.
             */
            static void applySceneEdit( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, const optional<SceneKey>& sceneKey, const vector<PropertyEditTarget>& listOther,
                                        const PropertyEditRequest& request )
            {
                if ( EditorPlaySessionSubsystem::routeSceneEdit( "Edit property" ) == EditorSceneEditRoute::Refused )
                    return;
                SceneTarget target;
                if ( tryResolveSceneTarget( scope, objectID, componentID, target ) == false )
                    return;
                const PropertyEditResult result = applyToTarget( request, target );
                if ( result == PropertyEditResult::Unresolved )
                {
                    SW_LOG_ERROR_ID( "PropertyGridViewModel.EditPathUnresolved", "Inspector: edit path '%#' (%# nodes) does not resolve on object %# of type %#", request._path._root.c_str(),
                                     request._path._listNode.size(), objectID, target._pType->_fullyQualifiedName.c_str() );
                    return;
                }
                // 더하기는 주 대상에 같은 키가 이미 있어 거절돼도 나머지에는 없을 수 있다. 그 밖의 거절(읽지 못한 글 등)은 나머지도 같다.
                const bool bAddsKey = request._type == PropertyEditType::AddMapEntry || request._type == PropertyEditType::AddKeyedElement;
                if ( result != PropertyEditResult::Applied && bAddsKey == false )
                    return;
                size_t failedCount = 0;
                for ( const PropertyEditTarget& other : listOther )
                {
                    const SceneTarget otherTarget = findOtherTarget( other, sceneKey );
                    if ( otherTarget._pObject == nullptr )
                        continue;
                    if ( otherTarget.hasInstance() == false || applyToTarget( request, otherTarget ) != PropertyEditResult::Applied )
                        ++failedCount;
                }
                if ( failedCount != 0 )
                {
                    SW_LOG_WARNING_ID( "PropertyGridViewModel.OtherTargetsNotApplied", "Inspector: '%#' was not applied to %# of %# other selected objects", request._path._root.c_str(), failedCount,
                                       listOther.size() );
                }
            }

            /** @brief float32 성분을 나란히 든 값의 칸(색 선택기가 아닌 벡터 · 행렬)이면 true 입니다. 다중 선택은 그 칸에서 바뀐 성분만 나머지에 씁니다. */
            static bool isComponentValue( const PropertyInfo& prop )
            {
                const PropertyGridBuiltinValue* pBuiltin = PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() );
                if ( pBuiltin == nullptr )
                    return false;
                const PropertyGridValueWidget widget   = pBuiltin->_widget;
                const bool                    bVector  = widget == PropertyGridValueWidget::Vector2 || widget == PropertyGridValueWidget::Vector3 || widget == PropertyGridValueWidget::Vector4;
                const bool                    bNumbers = bVector || widget == PropertyGridValueWidget::Matrix;
                return bNumbers && PropertyGridLayout::isColorRequested( prop ) == false;
            }

            /** @brief 성분 값 @p value 가 인스턴스 @p pInstance 의 지금 값과 다른 성분의 비트입니다. 읽지 못하면 0 입니다. */
            static uint64 findChangedComponents( const PropertyInfo& prop, const void* pInstance, const TaskValue& value )
            {
                const PropertyGridBuiltinValue* pBuiltin = PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() );
                const uint8*                    pCurrent = static_cast<const uint8*>( prop.getValuePointer<void>( pInstance ) );
                const uint8*                    pNext    = static_cast<const uint8*>( pBuiltin != nullptr ? pBuiltin->_pFindTaskValue( value ) : nullptr );
                if ( pCurrent == nullptr || pNext == nullptr )
                    return 0;
                uint64 mask = 0;
                for ( size_t component = 0; component < value.getStoredSize() / sizeof( float32 ); ++component )
                {
                    const size_t offset = component * sizeof( float32 );
                    if ( Memory::compare( pCurrent + offset, pNext + offset, sizeof( float32 ) ) != 0 )
                        mask |= uint64{ 1 } << component;
                }
                return mask;
            }

            /** @brief 씬 대상 편집 하나를 게임 단계에 넘깁니다(`EditorCommandSubsystem::requestSceneEdit`) — 람다는 범위 · id · 요청 값만 붙잡는다. */
            static void requestSceneEdit( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, const optional<SceneKey>& sceneKey, vector<PropertyEditTarget>&& listOther,
                                          PropertyEditRequest&& request )
            {
                EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, componentID, sceneKey, listOther = std::move( listOther ), request = std::move( request )]( EditorTransaction& /*transaction*/ )
                { applySceneEdit( scope, objectID, componentID, sceneKey, listOther, request ); } );
            }

            /**
             * @brief 씬 대상의 FUNCTION 호출 하나를 게임 단계에 넘깁니다. 호출은 오브젝트 편집 하나로 감싼다(바뀐 것이 있으면 되돌리기 한 단계 — 플레이 중에는 기록 없이,
             *        `PropertyGridObjectEdit::applyObjectEdit`). 선언으로 고르지 않는다 — 모든 호출이 기록 대상이라 "선언을 빠뜨린 변경 호출" 이 없다(언리얼 CallInEditor 의
             *        `FScopedTransaction` 과 같다). 결과는 @p pResult 칸(그리드가 가진 결과 칸 — 다음 UI 프레임이 읽는다)에 둔다. 람다는 id · 이름 · 인자 값만 붙잡는다.
             */
            static void requestInvoke( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, const optional<SceneKey>& sceneKey, vector<PropertyEditTarget>&& listOther,
                                       const hashed_string& methodName, const string& label, const vector<ReflectedValue>& listArgument,
                                       const shared_ptr<PropertyGridInvokeResult>& pResult )
            {
                EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, componentID, sceneKey, listOther = std::move( listOther ), methodName, label, listArgument, pResult]( EditorTransaction& transaction )
                {
                    pResult->begin( methodName.c_str() );
                    SceneTarget target;
                    if ( tryResolveSceneTarget( scope, objectID, componentID, target ) == false )
                        return;
                    invokeOn( transaction, target, methodName, label, listArgument, *pResult );
                    // 다중 선택의 나머지 — 한 거래라 되돌리기는 한 단계다. 그 사이 사라진 대상은 건너뛴다(세지 않는다).
                    for ( const PropertyEditTarget& other : listOther )
                    {
                        const SceneTarget otherTarget = findOtherTarget( other, sceneKey );
                        if ( otherTarget.hasInstance() )
                            invokeOn( transaction, otherTarget, methodName, label, listArgument, *pResult );
                    }
                } );
            }

            /** @brief 대상 하나에 이름으로 부르고(`ReflectionInvoke::callByName` — 없는 함수 · 틀린 인자는 결과 갈래로 온다) 결과를 더합니다. */
            static void invokeOn( EditorTransaction& transaction, const SceneTarget& target, const hashed_string& methodName, const string& label, const vector<ReflectedValue>& listArgument,
                                  PropertyGridInvokeResult& outResult )
            {
                ReflectCallResult result = ReflectCallResult::NotBound;
                ReflectedValue    returnValue;
                PropertyGridObjectEdit::applyObjectEdit( transaction, target._pObject, label, [&]
                { result = ReflectionInvoke::callByName( *target._pType, target._pInstance, methodName, listArgument, &returnValue ); } );
                outResult.record( result, returnValue );
            }

            /**
             * @brief 씬 대상의 이벤트 방송 하나를 게임 단계에 넘깁니다(기록하지 않는다 — 받는 쪽이 할 일이다). 이벤트는 이름으로 그때 다시 찾는다.
             * @details 받는 쪽이 씬을 바꿀 수 있으므로 길을 묻는다. 베이크 잠금(`Refused`)이면 방송하지 않는다.
             */
            static void requestBroadcast( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, const hashed_string& eventName )
            {
                EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [scope, objectID, componentID, eventName]( EditorTransaction& /*transaction*/ )
                {
                    if ( EditorPlaySessionSubsystem::routeSceneEdit( "Broadcast event" ) == EditorSceneEditRoute::Refused )
                        return;
                    SceneTarget target;
                    if ( tryResolveSceneTarget( scope, objectID, componentID, target ) == false )
                        return;
                    const EventInfo* pEvent = target._pType->findEvent( eventName );
                    if ( pEvent != nullptr )
                        (void)ReflectionInvoke::broadcastEvent( *pEvent, target._pInstance, {} );
                } );
            }

            /** @brief 열거형 값의 미리보기 글입니다. 비트 플래그는 켜진 이름을 ` | ` 로 잇고, 하나도 없으면 `None`(0) · `<Unknown>` 입니다. */
            static void formatEnumPreview( const EnumInfo& enumInfo, int64 value, string& outText )
            {
                outText.clear();
                if ( enumInfo._bIsBitFlag == false )
                {
                    const utf8* pName = enumInfo.getCStringByValue( value );
                    outText           = pName != nullptr ? pName : "<Unknown>";
                    return;
                }
                // 저장 글과 같은 규칙(단일 비트 이름만, `EnumInfo::collectFlagNames`)으로 잇는다 — 조합 열거자를 겹쳐 보이지 않는다.
                const string_view flagsText = enumInfo.getFlagsStringByValue( value );
                outText                     = flagsText.empty() ? string_view( "<Unknown>" ) : flagsText;
            }

            /** @brief 그릴 위젯이 없는 타입의 글입니다. */
            static string makeNoInspectorText( const PropertyInfo& prop )
            {
                return SW_LOCKEYFORMAT( "EdFormat", "NoInspectorFor", TextArgumentList().addText( "type", prop._typeName.c_str() ) );
            }

            /** @brief 내장 값의 읽기 전용 글입니다. 숫자 · 벡터는 표시 단위(@p scale)로 보인다. */
            static void formatReadOnlyBuiltin( const PropertyGridBuiltinValue& builtin, const void* pValue, float32 scale, string& outText )
            {
                fixed_string<constant::buffer::kMax512> textBuffer;
                switch ( builtin._widget )
                {
                    case PropertyGridValueWidget::Number:
                    {
                        float64                   number = 0.0;
                        int64                     integer{ 0 };
                        const ReflectBuiltinIndex index = static_cast<ReflectBuiltinIndex>( builtin._index );
                        if ( ReflectBuiltinInfo::readInteger( index, pValue, integer ) )
                        {
                            // readInteger 는 uint64 를 비트 그대로 int64 에 옮긴다. 2^63 위의 값을 음수로 보이지 않게 부호 없이 쓴다.
                            if ( index == ReflectBuiltinIndex::kuint64 )
                                formatstring( textBuffer, "%#", static_cast<uint64>( integer ) );
                            else
                                formatstring( textBuffer, "%#", integer );
                        }
                        else if ( ReflectBuiltinInfo::readNumber( index, pValue, number ) )
                        {
                            formatstring( textBuffer, "%#", number * static_cast<float64>( scale ) );
                        }
                        break;
                    }
                    case PropertyGridValueWidget::Duration:
                    {
                        // 칸 단위로 센 수다(배율은 `fillBuiltinRow` 가 칸 단위로 정했다)
                        const float64 shown = static_cast<float64>( static_cast<const Duration*>( pValue )->toNanoseconds() ) * static_cast<float64>( scale );
                        formatstring( textBuffer, "%#", shown );
                        break;
                    }
                    case PropertyGridValueWidget::Vector2:
                    {
                        const float2& value = *static_cast<const float2*>( pValue );
                        formatstring( textBuffer, "(%.2f, %.2f)", value._x, value._y );
                        break;
                    }
                    case PropertyGridValueWidget::Vector3:
                    {
                        const float3 shown = *static_cast<const float3*>( pValue ) * scale;
                        formatstring( textBuffer, "(%.2f, %.2f, %.2f)", shown._x, shown._y, shown._z );
                        break;
                    }
                    case PropertyGridValueWidget::Vector4:
                    {
                        const float4& value = *static_cast<const float4*>( pValue );
                        formatstring( textBuffer, "(%.2f, %.2f, %.2f, %.2f)", value._x, value._y, value._z,
                                      value._w );
                        break;
                    }
                    default:
                    {
                        builtin._pFormatValue( pValue, textBuffer.data(), textBuffer.capacity() );
                        break;
                    }
                }
                outText = textBuffer.c_str();
            }

            /** @brief 저장 꼴이 GUID 참조인 칸 형식(`AssetRef<T>` · `DataPath`)이면 true 입니다. */
            static bool isAssetReference( const hashed_string& typeName ) { return isAssetRefType( typeName ) || isDataPathType( typeName ); }

            /** @brief 칸 값(맵 키 · 시퀀스 원소도)의 표시 글입니다. 에셋 참조는 경로를 보인다 — 저장 꼴(`guid:<32자>`)은 사람이 읽지 못하고, 고친 글은 경로로 다시 넣는다(`AssetIndex::readReferenceText`). */
            static string formatValueText( const void* pValue, const hashed_string& typeName, const ReflectValueBinding* pBinding = nullptr )
            {
                if ( isAssetRefType( typeName ) )
                    return static_cast<const AssetRefBase*>( pValue )->path();
                if ( isAssetReference( typeName ) )
                {
                    const DataPath& path = *static_cast<const DataPath*>( pValue );
                    return path.isSet() ? path.get() : string{};
                }
                return ValueSerializer::formatValueText( ValueAddress{ pValue }, typeName, SerializeContext::getDefault( SerializePurpose::Authoring ), pBinding );
            }
        };
    } // namespace

    EditorPropertyGridTarget EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID )
    {
        EditorPropertyGridTarget target{};
        target._objectID    = objectID;
        target._componentID = componentID;
        target._scope       = scope;
        return target;
    }

    PropertyGridViewModel::PropertyGridViewModel()
        : _target{}
        , _editSpans{}
        , _pFavorites{ nullptr }
        , _pActionFavorites{ nullptr }
        , _layoutCache{}
        , _scratchUnitFormat{}
        , _listFilteredGroup{}
        , _listDevStateProperty{}
        , _listBinding{}
        , _rowDisplay{}
        , _uniqueReportedHandle{}
        , _pLastInvokeResult{ make_shared<PropertyGridInvokeResult>() }
        , _catalogKeyCache{}
        , _pCatalogKeyJob{}
    {
    }

    PropertyGridViewModel::~PropertyGridViewModel() = default;

    bool PropertyGridViewModel::beginTarget( const EditorPropertyGridTarget& target )
    {
        endTarget();
        optional<BoundTarget> resolved = BoundTarget::resolve( target );
        if ( resolved.has_value() == false )
            return false;
        _target = std::move( *resolved );
        return true;
    }

    void PropertyGridViewModel::endTarget()
    {
        _target = BoundTarget{};
        _listBinding.clear();
    }

    optional<PropertyGridViewModel::BoundTarget> PropertyGridViewModel::BoundTarget::resolve( const EditorPropertyGridTarget& desc )
    {
        BoundTarget target{};
        target._desc = desc;
        if ( desc._scope == EditorPropertyGridScope::None )
        {
            if ( desc._pInstance == nullptr || desc._pType == nullptr )
                return nullopt;
            // 씬 밖 대상은 타입으로 가른다 — 주인 패널이 인스턴스를 다시 만들어도(문서 다시 읽기) 펼침 · 높이가 남는다(예전 ImGui id 도 주소와 무관했다).
            target._keySalt = Hash::compute<HashAlgorithm::Local>( static_cast<uint64>( desc._pType->_fullyQualifiedName.getHash() ) );
            return target;
        }
        PropertyGridViewModelInternal::SceneTarget sceneTarget;
        if ( PropertyGridViewModelInternal::tryResolveSceneTarget( desc._scope, desc._objectID, desc._componentID, sceneTarget ) == false )
            return nullopt;
        target._desc._pInstance = sceneTarget._pInstance;
        target._desc._pType     = sceneTarget._pType;
        target._pComponent      = sceneTarget._pComponent;
        target._pObject         = sceneTarget._pObject;
        target._keySalt         = Hash::compute<HashAlgorithm::Local>( static_cast<uint64>( desc._scope ), desc._objectID, desc._componentID );
        return target;
    }

    const GameObjectManager* PropertyGridViewModel::BoundTarget::findOwnerManager() const
    {
        return _pObject != nullptr ? _pObject->getMutableManager() : nullptr;
    }

    ObjectAddress PropertyGridViewModel::BoundTarget::findDefaultInstance( const void* pInstance ) const
    {
        // 프리팹 인스턴스의 컴포넌트는 프리팹 원형의 값, 아니면 타입의 기본 인스턴스(CDO)다.
        // 언리얼 Details 의 Reset to Default 도 아키타입(프리팹이면 그 템플릿)을 먼저 본다. 중첩 구조체와 씬 밖 객체는 되돌릴 기본값이 없다.
        const bool bIsEditedComponent = _pComponent != nullptr && pInstance == static_cast<const void*>( _pComponent );
        if ( bIsEditedComponent == false )
            return ObjectAddress{ nullptr };
        return ObjectAddress{ PropertyGridViewModelInternal::findDefaultComponent( *_pComponent ) };
    }

    void PropertyGridViewModel::BoundTarget::collectOtherTargets( vector<PropertyEditTarget>& outListOther, optional<SceneKey>& outSceneKey ) const
    {
        if ( _pObject == nullptr || _desc._collectEditTargets.isBound() == false )
            return;
        outSceneKey = PropertyEditTarget::findSceneKey( *_pObject );
        vector<Component*> listComponent;
        _desc._collectEditTargets( listComponent );
        for ( const Component* pEdited : listComponent )
        {
            const bool bOtherComponent = pEdited != nullptr && pEdited != _pComponent;
            if ( bOtherComponent )
                outListOther.push_back( PropertyEditTarget::make( pEdited->getOwner(), pEdited ) );
        }
    }

    PropertyGridViewModel::RowDisplayState::RowDisplayState()
        : _mapHeight{}
        , _uniqueFlippedKey{}
    {
    }

    bool PropertyGridViewModel::RowDisplayState::isExpanded( uint64 key, bool bDefaultOpen ) const
    {
        return ContainerUtil::contains( _uniqueFlippedKey, key ) != bDefaultOpen;
    }

    void PropertyGridViewModel::RowDisplayState::storeExpanded( uint64 key, bool bDefaultOpen, bool bExpanded )
    {
        if ( bExpanded == bDefaultOpen )
            _uniqueFlippedKey.erase( key );
        else
            _uniqueFlippedKey.insert( key );
    }

    float32 PropertyGridViewModel::RowDisplayState::findHeight( uint64 key, float32 defaultHeight ) const
    {
        const auto it = _mapHeight.find( key );
        return it != _mapHeight.end() ? it->second : defaultHeight;
    }

    void PropertyGridViewModel::RowDisplayState::storeHeight( uint64 key, float32 height )
    {
        // 키는 대상 · 프로퍼티마다라 선택을 오가면 쌓인다 — 넘으면 비우고 다시 잰다(한 프레임 자리 셈이 기본 높이로 돌아갈 뿐이다).
        constexpr size_t kMaxHeightCount = 8192;
        if ( _mapHeight.size() >= kMaxHeightCount )
            _mapHeight.clear();
        _mapHeight[key] = height;
    }

    // ------------------------------------------------------------------------------
    // 값 행
    // ------------------------------------------------------------------------------
    void PropertyGridViewModel::gather( const PropertyGridGatherParams& params, PropertyGridViewState& outState )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.propertyGrid.gather" );
        outState._rowCount    = 0;
        outState._filledCount = 0;
        outState._bNoMatch    = SW_FALSE;
        outState._bHasRows    = SW_FALSE;
        _listBinding.clear();
        if ( _target.isBound() == false )
            return;
        const TypeInfo& type = *_target._desc._pType;

        // 무엇을 어떤 순서로 그릴지는 `PropertyGridLayout` 이 정한다. 상속한 프로퍼티까지 포함하고, 카테고리는 기반 클래스부터 처음 나온 순서다.
        // 묶음은 (타입, 그린 이름, 검색 글, 레지스트리 세대)가 같으면 캐시한 것을 쓴다. 즐겨찾기 · 바뀐 것만 보기는 남는 줄만 `_listFilteredGroup` 에 옮긴다.
        static const vector<hashed_string> s_listNoDrawnName{};
        const EditorListFilter             filter{ params._filterText };
        const vector<PropertyGridGroup>&   listCachedGroup =
            _layoutCache.getOrCreateGroups( type, params._pListDrawnName != nullptr ? *params._pListDrawnName : s_listNoDrawnName, filter, params._filterText,
                                            TypeRegistry::getGeneration(), true );
        const vector<PropertyGridGroup>* pListGroup     = &listCachedGroup;
        const bool                       bFavoritesOnly = params._bFavoritesOnly && hasFavorites();
        if ( bFavoritesOnly )
        {
            keepFavoriteProperties( type, listCachedGroup, _listFilteredGroup );
            pListGroup = &_listFilteredGroup;
            if ( _listFilteredGroup.empty() )
                return;
        }
        // 손으로 싣는 값 · 저장하지 않는 값(개발 구성 칸)은 묶음에 없다. 즐겨찾기 · 바뀐 것만 보기는 고칠 수 있는 칸만 다루므로 내지 않는다.
        _listDevStateProperty.clear();
        const bool bEditableOnly = bFavoritesOnly || params._bModifiedOnly == SW_TRUE;
        if ( _target._pComponent != nullptr && bEditableOnly == false )
        {
            DevStateText::collectProperties( type, _listDevStateProperty );
            VectorUtil::removeIf( _listDevStateProperty, [&filter]( const PropertyInfo* pProp )
            { return filter.matches( pProp->_name.view() ) == false; } );
        }
        if ( pListGroup->empty() && _listDevStateProperty.empty() )
        {
            outState._bNoMatch = filter.isActive() ? SW_TRUE : SW_FALSE;
            return;
        }
        // 컴포넌트이면 프리팹 원형이나 그 타입의 기본 인스턴스(CDO)와 비교한다(`findDefaultInstance`). 중첩 구조체와 씬 밖 객체는 메타의 기본값 텍스트만 있다.
        const MutableObjectAddress instance{ _target._desc._pInstance };
        const ObjectAddress        defaultInstance = _target.findDefaultInstance( _target._desc._pInstance );
        if ( params._bModifiedOnly )
        {
            if ( pListGroup == &_listFilteredGroup )
                removeDefaultValued( instance, defaultInstance, _listFilteredGroup ); // 즐겨찾기로 이미 거른 목록이라 제자리에서 뺀다
            else
                keepModifiedProperties( instance, defaultInstance, listCachedGroup, _listFilteredGroup );
            pListGroup = &_listFilteredGroup;
            if ( _listFilteredGroup.empty() )
                return;
        }
        outState._bHasRows = SW_TRUE;

        // 행 메뉴의 즐겨찾기 토글은 대상 자신(컴포넌트나 오브젝트)의 프로퍼티에만 둔다. 중첩 구조체의 필드는 키가 대상 타입이 아니다.
        const bool                         bFavoriteTarget = hasFavorites() && _target.isSceneTarget();
        const uint64                       salt            = Hash::compute<HashAlgorithm::Local>( _target._keySalt, bFavoritesOnly ? 1u : 0u ); // 즐겨찾기 구역은 본문과 펼침을 나누지 않는다(ImGui id 도 다르다)
        const PropertyGridRowVisibleRange& window          = params._window;
        const float32                      margin          = ( window._clipMaxY - window._clipMinY ) * PropertyGridViewModelInternal::kOffscreenMarginRatio;
        float32                            rowY            = window._originY;
        const auto                         isOnScreen      = [&window, margin]( float32 top, float32 height )
        { return window._bSkipOffscreen == SW_FALSE || ( top + height >= window._clipMinY - margin && top <= window._clipMaxY + margin ); };

        for ( const PropertyGridGroup& group : *pListGroup )
        {
            const uint64      categoryKey     = Hash::compute<HashAlgorithm::Local>( salt, Hash::compute( group._category, TextCase::Exact ) );
            PropertyValueRow& category        = appendRow( outState, PropertyRowType::Category, 0, categoryKey );
            _listBinding.back()._bDefaultOpen = 1; // 카테고리는 처음에 펼쳐져 있다(언리얼 Details 와 같다)
            if ( params._openAllRequest != OpenAllRequest::None )
                _rowDisplay.storeExpanded( categoryKey, true, params._openAllRequest == OpenAllRequest::ExpandAll );
            const bool bCategoryOpen = _rowDisplay.isExpanded( categoryKey, true );
            category._label          = group._category;
            category._bExpanded      = bCategoryOpen ? SW_TRUE : SW_FALSE;
            rowY += _rowDisplay.findHeight( categoryKey, window._headerHeight );
            if ( bCategoryOpen == false )
                continue;

            for ( const PropertyGridItem& item : group._listItem )
            {
                const PropertyInfo& prop = *item._pProperty;
                // `EditCondition` 이 거짓이면 막고 `VisibleCondition` 이 거짓이면 숨긴다.
                const PropertyEditState editState = PropertyGridLayout::getEditState( prop, instance );
                if ( editState == PropertyEditState::Hidden )
                    continue;
                const uint64  rowKey    = Hash::compute<HashAlgorithm::Local>( salt, static_cast<uint64>( prop._name.getHash() ) );
                const float32 rowHeight = _rowDisplay.findHeight( rowKey, window._rowHeight );
                const bool    bOnScreen = isOnScreen( rowY, rowHeight );
                rowY += rowHeight;
                if ( bOnScreen == false )
                {
                    PropertyValueRow& skipped = appendRow( outState, PropertyRowType::Skipped, 0, rowKey );
                    skipped._height           = rowHeight;
                    skipped._propName         = prop._name;
                    if ( window._bNameSkippedRows )
                    {
                        skipped._markName = type._name.c_str();
                        skipped._markName += ".";
                        skipped._markName += prop._name.c_str();
                    }
                    continue;
                }

                const uint32 rowID = outState._rowCount;
                appendValueRow( outState, instance, prop, 0, constant::InvalidIndex::kUint32, rowKey, nullopt, editState == PropertyEditState::Disabled, item._pDisplay );
                // 깊이 0 행만의 값: 이름 칸(혼합 · 즐겨찾기 · 되돌리기 단추 · 표식). 자식이 행을 더했어도 번호로 다시 찾는다.
                PropertyValueRow& row = outState._listRow[rowID];
                row._markName         = type._name.c_str();
                row._markName += ".";
                row._markName += prop._name.c_str();
                row._bMixed            = _target.isMixed( prop ) ? SW_TRUE : SW_FALSE;
                row._favoriteKey       = item._pDisplay->_favoriteKey; // 묶음을 지을 때 만든 키
                row._bFavoriteTarget   = bFavoriteTarget ? SW_TRUE : SW_FALSE;
                row._bFavorite         = ( bFavoriteTarget && isFavorite( row._favoriteKey ) ) ? SW_TRUE : SW_FALSE;
                row._bModified         = EditorDefaultObjectSubsystem::isDefaultValue( prop, instance, defaultInstance ) ? SW_FALSE : SW_TRUE;
                const bool bHasDefault = defaultInstance.get() != nullptr;
                row._bCanReset         = ( bHasDefault && prop._bIsContainer == SW_FALSE ) ? SW_TRUE : SW_FALSE; // 되돌리기는 값 글을 넣는 편집이라 컨테이너에는 길이 없다(`PropertyEditType::SetText`)
                row._bTransient        = prop._metadata->hasFlag( PropertyMetadataFlag::NoSave ) ? SW_TRUE : SW_FALSE;
                // 타입 핸들은 선택기만이 입력 길이다. 글로 붙이면 대상 타입을 확인하지 않은 값이 들어간다.
                row._bPasteAllowed = prop._handleTargetTypeName.empty() ? SW_TRUE : SW_FALSE;
            }
        }
        if ( _listDevStateProperty.empty() )
            return;

        // 개발 구성 칸 — 읽기 전용 글(`object.dump` 와 같은 글)이다. 접어 두고 펼친 때만 값을 걷는다.
        const uint64 devStateKey = Hash::compute<HashAlgorithm::Local>( salt, Hash::compute( string_view{ PropertyGridViewModelInternal::kDevStateCategory }, TextCase::Exact ) );
        if ( params._openAllRequest != OpenAllRequest::None )
            _rowDisplay.storeExpanded( devStateKey, false, params._openAllRequest == OpenAllRequest::ExpandAll );
        const bool        bDevStateOpen = _rowDisplay.isExpanded( devStateKey, false );
        PropertyValueRow& devState      = appendRow( outState, PropertyRowType::Category, 0, devStateKey );
        devState._label                 = PropertyGridViewModelInternal::kDevStateCategory;
        devState._bExpanded             = bDevStateOpen ? SW_TRUE : SW_FALSE;
        rowY += _rowDisplay.findHeight( devStateKey, window._headerHeight );
        if ( bDevStateOpen == false )
            return;
        for ( const PropertyInfo* pProp : _listDevStateProperty )
        {
            const uint64      rowKey    = Hash::compute<HashAlgorithm::Local>( devStateKey, static_cast<uint64>( pProp->_name.getHash() ) );
            const float32     rowHeight = _rowDisplay.findHeight( rowKey, window._rowHeight );
            const bool        bOnScreen = isOnScreen( rowY, rowHeight );
            PropertyValueRow& row       = appendRow( outState, bOnScreen ? PropertyRowType::Unreadable : PropertyRowType::Skipped, 0, rowKey );
            rowY += rowHeight;
            row._height   = rowHeight;
            row._propName = pProp->_name;
            if ( bOnScreen || window._bNameSkippedRows )
            {
                row._markName = type._name.c_str();
                row._markName += ".";
                row._markName += pProp->_name.c_str();
            }
            if ( bOnScreen == false )
                continue;
            row._label     = pProp->_name.c_str();
            row._tooltip   = pProp->_typeName.c_str(); // 형식은 툴팁에만 둔다 — `_typeName` 을 채우면 그리기 확장이 값 자리 없는 행을 받는다
            row._valueText = DevStateText::formatProperty( *pProp, _target._desc._pInstance );
            row._bReadOnly = SW_TRUE;
        }
    }

    PropertyValueRow& PropertyGridViewModel::appendRow( PropertyGridViewState& outState, PropertyRowType type, uint16 depth, uint64 key )
    {
        if ( outState._rowCount == outState._listRow.size() )
            outState._listRow.emplace_back();
        const uint32      rowID = outState._rowCount++;
        PropertyValueRow& row   = outState._listRow[rowID];
        row.clear();
        row._type        = type;
        row._depth       = depth;
        row._key         = key;
        row._rowID       = rowID;
        row._parentRowID = rowID;
        RowBinding binding{};
        binding._key         = key;
        binding._rootRowID   = rowID;
        binding._parentRowID = rowID; // 자식 행은 부모가 고쳐 쓴다(`appendChildRows`)
        _listBinding.push_back( binding );
        if ( type != PropertyRowType::Category && type != PropertyRowType::Skipped )
            ++outState._filledCount;
        return row;
    }

    void PropertyGridViewModel::appendValueRow( PropertyGridViewState& outState, const MutableObjectAddress instance, const PropertyInfo& prop, uint16 depth, uint32 rootRowID, uint64 key,
                                                optional<PropertyPathStep> child, bool bDisabled, PropertyGridDisplay* pDisplay )
    {
        using Internal = PropertyGridViewModelInternal;

        PropertyValueRow& row   = appendRow( outState, PropertyRowType::Unreadable, depth, key );
        const uint32      rowID = row._rowID;
        RowBinding&       bind  = _listBinding.back();
        bind._instance          = instance;
        bind._pProp             = &prop;
        bind._pDisplay          = pDisplay;
        bind._rootRowID         = rootRowID == constant::InvalidIndex::kUint32 ? rowID : rootRowID;
        bind._child             = child;

        const bool bReadOnly = prop._metadata->hasFlag( PropertyMetadataFlag::ReadOnly );
        row._child           = child;
        row._label           = _layoutCache.getOrCreateLabel( prop ); // 같은 프로퍼티는 프레임마다 같은 글이다 — 캐시에서 복사한다(저장 공간을 다시 쓴다)
        row._tooltip         = prop._metadata->getEditor()._tooltip.c_str();
        row._typeName        = prop._typeName;
        row._propName        = prop._name;
        row._bReadOnly       = bReadOnly ? SW_TRUE : SW_FALSE;
        row._bDisabled       = bDisabled ? SW_TRUE : SW_FALSE;

        // 위젯 종류는 그리기 순서와 같다: 내장 값 → 그리기 확장 → 열거형 → 컨테이너 → 구조체 → 없음(`EditorPropertyGrid` 가 확장을 먼저 부른다).
        const PropertyGridBuiltinValue* pBuiltin = PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() );
        if ( pBuiltin != nullptr )
        {
            fillBuiltinRow( row, instance, prop, *pBuiltin, pDisplay );
            return;
        }
        if ( getPropertyDrawerSubsystem().find( prop._typeName.c_str() ) != nullptr )
        {
            // 확장(`IPropertyDrawer`)이 맡는 타입 — 값은 글로 넘긴다(확장이 자기 형식으로 읽는다).
            row._type             = PropertyRowType::Text;
            const void* pAssetRef = PropertyGridViewModelInternal::isAssetReference( prop._typeName ) ? prop.getValuePointer<void>( instance.get() ) : nullptr;
            row._valueText        = pAssetRef != nullptr ? PropertyGridViewModelInternal::formatValueText( pAssetRef, prop._typeName )
                                                         : PropertySerializer::formatPropertyText( prop, instance, SerializeContext::getDefault( SerializePurpose::Authoring ) );
            row._bAssetPath       = prop._metadata->hasFlag( PropertyMetadataFlag::AssetPath ) ? SW_TRUE : SW_FALSE;
            return;
        }

        const TypeRegistry& registry  = getTypeRegistry();
        const EnumInfo*     pEnumInfo = registry.findEnum( prop._typeName );
        if ( pEnumInfo != nullptr )
        {
            // enum 의 실제 크기(`EnumInfo::_size` 와 부호)로 읽는다. 항상 int32 로 읽으면 이웃 바이트가 섞여 멀쩡한 값이 "<Unknown>" 으로 보인다.
            const void* pEnumMemory = prop.getValuePointer<void>( instance.get() );
            if ( pEnumMemory == nullptr )
                return;
            row._type      = pEnumInfo->_bIsBitFlag ? PropertyRowType::BitFlagEnum : PropertyRowType::Enum;
            row._enumValue = pEnumInfo->readValueFromMemory( pEnumMemory );
            Internal::formatEnumPreview( *pEnumInfo, row._enumValue, row._valueText ); // 선택지는 행에 싣지 않는다 — 콤보가 열릴 때 `collectEnumChoices` 로 모은다
            return;
        }

        if ( prop._bIsContainer && prop._container._pWrapper != nullptr )
        {
            // 모든 분기가 무언가를 보인다. 아무것도 보이지 않으면 값이 비었는지, 그리지 못하는 것인지 화면만 보고는 구분할 수 없다.
            void* pContainer = prop.getRawPointer( instance.get() );
            if ( pContainer == nullptr )
            {
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "컨테이너를 읽을 수 없습니다 (%#)", prop._typeName.c_str() );
                row._valueText = text.c_str();
                return;
            }
            fixed_string<constant::buffer::kMax128> header;
            const ISequenceContainerWrapper*        pSeq = prop._container._pWrapper->asSequence();
            if ( pSeq == nullptr )
            {
                const IMapContainerWrapper* pMap = prop._container._pWrapper->asMap();
                if ( pMap == nullptr )
                {
                    row._valueText = Internal::makeNoInspectorText( prop );
                    return;
                }
                row._type         = PropertyRowType::Map;
                row._elementCount = static_cast<uint32>( pMap->getSize( pContainer ) );
                formatstring( header, "[%# -> %#] (%# entries)", prop._container._keyTypeName.c_str(), prop._container._elementTypeName.c_str(), row._elementCount );
                // 열거자마다 한 칸인 맵(`EnumArray`)은 항목을 더하거나 지울 수 없다 — 값만 고친다.
                row._bCanAddRemove = ( bReadOnly == false && pMap->isFixedSize() == false ) ? SW_TRUE : SW_FALSE;
            }
            else
            {
                // 원소가 곧 정렬 키이거나 해시 키인 컨테이너(`set`)는 제자리에서 고칠 수 없으므로 지우고 다시 넣는다.
                const bool bKeyed = pSeq->allowsInPlaceElementWrite() == false;
                row._type         = bKeyed ? PropertyRowType::KeyedSequence : PropertyRowType::Sequence;
                row._elementCount = static_cast<uint32>( pSeq->getSize( pContainer ) );
                // 고정 배열은 원소 수가 정해져 있다. 추가와 비우기는 아무 일도 하지 않으므로 두지 않는다.
                row._bCanAddRemove = ( bReadOnly == false && ( bKeyed || pSeq->isFixedSize() == false ) ) ? SW_TRUE : SW_FALSE;
                // optional 은 원소 하나가 곧 값이다. 머리에 "값 있음" 체크를 두고 값 행을 펼쳐 둔다(언리얼 디테일 패널의 TOptional 체크와 같은 꼴).
                row._bOptional = pSeq->isOptional() ? SW_TRUE : SW_FALSE;
                if ( row._bOptional != SW_FALSE )
                    formatstring( header, row._elementCount != 0 ? "[%#]" : "[%#] (unset)", prop._container._elementTypeName.c_str() );
                else
                    formatstring( header, "[%#] (%# elements)", prop._container._elementTypeName.c_str(), row._elementCount );
            }
            row._valueText = header.c_str();
        }
        else
        {
            const TypeInfo* pFieldType = registry.findType( prop._typeName );
            if ( pFieldType == nullptr )
            {
                row._valueText = Internal::makeNoInspectorText( prop );
                return;
            }
            if ( prop.getRawPointer( instance.get() ) == nullptr )
                return;
            row._type = PropertyRowType::Struct;
            fixed_string<constant::buffer::kMax128> header;
            formatstring( header, "[%#]", prop._typeName.c_str() );
            row._valueText = header.c_str();
        }

        // 노드(구조체 · 컨테이너): 펼쳐 있으면 자식 행을 바로 뒤에 낸다. 여기부터 `row` 는 자식이 행을 더하면 옮겨질 수 있다.
        const bool bExpanded = _rowDisplay.isExpanded( key, row._bOptional != SW_FALSE );
        row._bExpanded       = bExpanded ? SW_TRUE : SW_FALSE;
        if ( bExpanded )
            appendChildRows( outState, rowID, instance, prop );
    }

    void PropertyGridViewModel::appendChildRows( PropertyGridViewState& outState, uint32 rowID, const MutableObjectAddress instance, const PropertyInfo& prop )
    {
        using Internal = PropertyGridViewModelInternal;

        const uint32 rootRowID  = _listBinding[rowID]._rootRowID;
        const uint64 parentKey  = _listBinding[rowID]._key;
        const uint16 childDepth = static_cast<uint16>( outState._listRow[rowID]._depth + 1 );
        const bool   bDisabled  = outState._listRow[rowID]._bDisabled != SW_FALSE;
        const bool   bReadOnly  = prop._metadata->hasFlag( PropertyMetadataFlag::ReadOnly );

        if ( prop._bIsContainer == false || prop._container._pWrapper == nullptr )
        {
            const TypeInfo* pFieldType = getTypeRegistry().findType( prop._typeName );
            void*           pNestedPtr = prop.getRawPointer( instance.get() );
            if ( pFieldType == nullptr || pNestedPtr == nullptr )
                return;
            pFieldType->forEachProperty( [&]( const PropertyInfo& nestedProp )
            {
                // 구조체 필드의 값 주소는 그 구조체 타입의 객체 주소다.
                const PropertyEditState editState = PropertyGridLayout::getEditState( nestedProp, ObjectAddress{ pNestedPtr } );
                if ( editState == PropertyEditState::Hidden )
                    return;
                const uint32 childRowID = outState._rowCount;
                appendValueRow( outState, MutableObjectAddress{ pNestedPtr }, nestedProp, childDepth, rootRowID, Hash::compute<HashAlgorithm::Local>( parentKey, static_cast<uint64>( nestedProp._name.getHash() ) ),
                                PropertyPathStep::Field, bDisabled || editState == PropertyEditState::Disabled, nullptr );
                PropertyValueRow& child = outState._listRow[childRowID];
                child._parentRowID      = rowID;
                child._markName         = pFieldType->_name.c_str();
                child._markName += ".";
                child._markName += nestedProp._name.c_str();
                _listBinding[childRowID]._parentRowID = rowID;
            } ); // 구조체의 기반 필드도 그린다(컴포넌트와 같은 규칙)
            return;
        }

        void* const pContainer = prop.getRawPointer( instance.get() );
        if ( pContainer == nullptr )
            return;
        // 원소 위젯도 같은 규칙을 받아야 한다. `ReadOnly` 가 단추만 가리면 `ReadOnly` 컨테이너의 원소가 그대로 편집된다.
        const bool bElementDisabled = bDisabled || EditorSessionPolicy::allowsContainerElementEdits( bReadOnly, true ) == false;

        const ISequenceContainerWrapper* pSeq = prop._container._pWrapper->asSequence();
        if ( pSeq == nullptr )
        {
            const IMapContainerWrapper* pMap = prop._container._pWrapper->asMap();
            if ( pMap == nullptr )
                return;
            // 값은 맵 노드 안에서 바로 고친다(값 프로퍼티는 오프셋 0 이라 값 주소가 곧 객체 주소다). 지우기는 맵 행 번호로 부른다.
            const PropertyInfo& valueProp = _layoutCache.getOrCreateElementProperty( prop );
            uint32              ordinal   = 0;
            // 순회는 동기라 본문을 지역 람다로 두고 그 참조 하나만 델리게이트에 넘긴다(참조 캡처가 많아 인라인 버퍼 40 B 를 넘는다).
            const auto visitEntry = [&]( const void* pKey, void* pValue )
            {
                const uint32 childRowID = outState._rowCount;
                appendValueRow( outState, MutableObjectAddress{ pValue }, valueProp, childDepth, rootRowID, Hash::compute<HashAlgorithm::Local>( parentKey, static_cast<uint64>( ordinal ) ),
                                PropertyPathStep::MapValue, bElementDisabled, nullptr );
                PropertyValueRow& entry               = outState._listRow[childRowID];
                entry._parentRowID                    = rowID;
                entry._ordinal                        = ordinal;
                entry._label                          = Internal::formatValueText( pKey, prop._container._keyTypeName );
                entry._bRemovable                     = bReadOnly ? SW_FALSE : SW_TRUE;
                _listBinding[childRowID]._parentRowID = rowID;
                _listBinding[childRowID]._ordinal     = ordinal;
                ++ordinal;
            };
            pMap->forEachMutable( pContainer, SW_DELEGATE_LAMBDA( MapForEachMutableDelegate, [&visitEntry]( const void* pKey, void* pValue )
            { visitEntry( pKey, pValue ); } ) );
            return;
        }

        const size_t count = pSeq->getSize( pContainer );
        if ( pSeq->allowsInPlaceElementWrite() == false )
        {
            // 원소는 글 입력란이다. 고치면 컨테이너 행 번호로 지우고 다시 넣는다(원소가 곧 정렬 키라 제자리에 쓰면 트리가 깨진다).
            for ( size_t elementIndex = 0; elementIndex < count; ++elementIndex )
            {
                PropertyValueRow& element = appendRow( outState, PropertyRowType::KeyedElement, childDepth, Hash::compute<HashAlgorithm::Local>( parentKey, static_cast<uint64>( elementIndex ) ) );
                RowBinding&       bind    = _listBinding.back();
                bind._instance            = instance;
                bind._pProp               = &prop;
                bind._rootRowID           = rootRowID;
                bind._parentRowID         = rowID; // 값 자리가 컨테이너 행과 같다 — 경로 마디가 없다(`_child` 는 빈 값)
                element._parentRowID      = rowID;
                element._ordinal          = static_cast<uint32>( elementIndex );
                element._valueText        = Internal::formatValueText( pSeq->getElementConst( pContainer, elementIndex ), prop._container._elementTypeName, prop.findElementBinding() );
                element._typeName         = prop._container._elementTypeName;
                element._propName         = prop._name;
                element._bRemovable       = bReadOnly ? SW_FALSE : SW_TRUE;
                element._bReadOnly        = bElementDisabled ? SW_TRUE : SW_FALSE;
                element._bDisabled        = bElementDisabled ? SW_TRUE : SW_FALSE;
            }
            return;
        }

        const PropertyInfo& elementProp = _layoutCache.getOrCreateElementProperty( prop );
        for ( size_t elementIndex = 0; elementIndex < count; ++elementIndex )
        {
            void* pElement = pSeq->getElement( pContainer, elementIndex );
            if ( pElement == nullptr )
                continue;
            // 원소 프로퍼티는 오프셋 0 이라 원소의 값 주소가 곧 그 프로퍼티를 가진 객체 주소다.
            const uint32 childRowID = outState._rowCount;
            appendValueRow( outState, MutableObjectAddress{ pElement }, elementProp, childDepth, rootRowID, Hash::compute<HashAlgorithm::Local>( parentKey, static_cast<uint64>( elementIndex ) ), PropertyPathStep::Element,
                            bElementDisabled, nullptr );
            PropertyValueRow&                      element = outState._listRow[childRowID];
            fixed_string<constant::buffer::kMax32> label;
            formatstring( label, "[%#]", elementIndex );
            element._label                        = pSeq->isOptional() ? "value" : label.c_str(); // optional 의 원소는 번호가 없는 칸의 값이다
            element._parentRowID                  = rowID;
            element._ordinal                      = static_cast<uint32>( elementIndex );
            _listBinding[childRowID]._parentRowID = rowID;
            _listBinding[childRowID]._ordinal     = static_cast<uint32>( elementIndex );
        }
    }

    void PropertyGridViewModel::fillBuiltinRow( PropertyValueRow& row, const MutableObjectAddress instance, const PropertyInfo& prop, const PropertyGridBuiltinValue& builtin,
                                                const PropertyGridDisplay* pDisplay )
    {
        // 비트필드는 포인터를 잡을 수 없으므로 값으로 읽는다. 정수 계열과 bool 이 같은 체크박스를 쓴다.
        if ( prop._bIsBitField == SW_TRUE )
        {
            const bool bValue = prop.getValue<bool>( instance.get() );
            row._type         = PropertyRowType::BitField;
            row._value        = TaskValue{ bValue };
            row._valueText    = bValue ? "true" : "false";
            return;
        }
        const void* pValue = prop.getValuePointer<void>( instance.get() );
        if ( pValue == nullptr )
            return;
        row._type         = PropertyRowType::Builtin;
        row._widget       = builtin._widget;
        row._builtinIndex = builtin._index;
        row._value        = builtin._pReadValue( pValue );

        const PropertyGridDisplayUnit unit = pDisplay != nullptr ? pDisplay->_unit : PropertyGridLayout::getDisplayUnit( prop );
        row._scale                         = unit._scale;
        row._dragSpeed                     = unit._dragSpeed;
        if ( builtin._widget == PropertyGridValueWidget::Number )
        {
            row._range = PropertyGridLayout::getNumericRange( prop, ObjectAddress{ instance } ); // 필드 이름 형태 경계는 이 객체의 그 필드 값이다
        }
        else if ( builtin._widget == PropertyGridValueWidget::Duration && prop.getDurationKeyUnit() != 0 )
        {
            // 시간 길이는 칸 단위로 센 수로 보이고 고친다(`PropertyInfo::readNumber`). 범위(Min · Max · UIMin · UIMax)도 그 단위로 적힌다.
            row._scale = static_cast<float32>( 1.0 / static_cast<float64>( prop.getDurationKeyUnit() ) );
            row._range = PropertyGridLayout::getNumericRange( prop, ObjectAddress{ instance } );
        }
        else if ( builtin._widget == PropertyGridValueWidget::Vector3 || builtin._widget == PropertyGridValueWidget::Vector4 )
        {
            row._bColor    = PropertyGridLayout::isColorRequested( prop ) ? SW_TRUE : SW_FALSE;
            row._bColorHDR = prop._metadata->getEditor()._bColorHDR ? SW_TRUE : SW_FALSE;
        }
        else if ( builtin._widget == PropertyGridValueWidget::Text || builtin._widget == PropertyGridValueWidget::Name )
        {
            row._bMultiline = prop._metadata->getEditor()._bMultiline ? SW_TRUE : SW_FALSE;
            if ( builtin._widget == PropertyGridValueWidget::Name )
                row._nameSource = prop._metadata->_nameSource;
        }

        // 대상 타입이 있는 핸들(`TComponentHandle<T>`)은 선택기만 그린다 — 쓰는 값은 열거한 컴포넌트의 `getHandle()` 뿐이다.
        if ( prop._handleTargetTypeName.empty() == false )
        {
            row._bHandlePicker               = SW_TRUE;
            row._handleTargetTypeName        = prop._handleTargetTypeName;
            expected<string, string> preview = describeComponentHandle( prop._handleTargetTypeName, *static_cast<const ComponentHandle*>( pValue ), row._handleState );
            row._valueText                   = preview.has_value() ? std::move( *preview ) : std::move( preview.error() ); // 칸에는 오류 글도 보인다
            if ( preview.has_value() == false )
            {
                // 활성 씬이나 모든 컴포넌트로 넓히는 것은 폴백이다 — 오류 글과 한 번의 로그로 멈춘다.
                row._bHandleUnavailable = SW_TRUE;
                if ( _uniqueReportedHandle.insert( row._key ).second )
                    SW_LOG_ERROR_ID( "PropertyGridViewModel.InspectorComponentHandleCannot", "Inspector: component handle '%#' cannot be edited: %#", prop._name.c_str(), row._valueText.c_str() );
            }
            return;
        }
        if ( row._bReadOnly != SW_FALSE )
            PropertyGridViewModelInternal::formatReadOnlyBuiltin( builtin, pValue, row._scale, row._valueText );
    }

    bool PropertyGridViewModel::tryGetRowValue( uint32 rowID, MutableObjectAddress& outInstance, const PropertyInfo*& pOutProp ) const
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return false;
        outInstance = pBinding->_instance;
        pOutProp    = pBinding->_pProp;
        return true;
    }

    const PropertyGridViewModel::RowBinding* PropertyGridViewModel::findBinding( uint32 rowID ) const
    {
        return rowID < _listBinding.size() ? &_listBinding[rowID] : nullptr;
    }

    const PropertyGridViewModel::RowBinding* PropertyGridViewModel::findValueBinding( uint32 rowID ) const
    {
        const RowBinding* pBinding = findBinding( rowID );
        return ( pBinding != nullptr && pBinding->_pProp != nullptr && pBinding->_instance.get() != nullptr ) ? pBinding : nullptr;
    }

    const utf8* PropertyGridViewModel::getOrCreateUnitNumberFormat( uint32 rowID, const utf8* pNumberFormat )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return pNumberFormat;
        PropertyGridDisplay* const pDisplay = pBinding->_pDisplay;
        if ( pDisplay == nullptr )
        {
            // 묶음 밖(컨테이너 원소 · 맵 값 · 중첩 필드)은 표시 정보가 없다 — 부를 때마다 짓는다.
            _scratchUnitFormat = PropertyGridLayout::appendUnitSuffix( pNumberFormat, PropertyGridLayout::getDisplayUnit( *pBinding->_pProp )._suffix );
            return _scratchUnitFormat.c_str();
        }
        if ( pDisplay->_pUnitFormatBase != pNumberFormat )
        {
            pDisplay->_unitFormat      = PropertyGridLayout::appendUnitSuffix( pNumberFormat, pDisplay->_unit._suffix );
            pDisplay->_pUnitFormatBase = pNumberFormat;
        }
        return pDisplay->_unitFormat.c_str();
    }

    void PropertyGridViewModel::setRowExpanded( uint32 rowID, bool bExpanded )
    {
        // 보기만 바꾼다 — 되돌리기 · 씬 dirty 에 남지 않는다.
        const RowBinding* pBinding = findBinding( rowID );
        if ( pBinding != nullptr )
            _rowDisplay.storeExpanded( pBinding->_key, pBinding->_bDefaultOpen != 0, bExpanded );
    }

    void PropertyGridViewModel::setRowHeight( uint32 rowID, float32 height )
    {
        // 보기만 바꾼다.
        const RowBinding* pBinding = findBinding( rowID );
        if ( pBinding != nullptr && height > 0.0f )
            _rowDisplay.storeHeight( pBinding->_key, height );
    }

    // ------------------------------------------------------------------------------
    // 즐겨찾기 · 거르기
    // ------------------------------------------------------------------------------
    bool PropertyGridViewModel::isFavorite( string_view favoriteKey ) const
    {
        return _pFavorites != nullptr && _pFavorites->contains( favoriteKey );
    }

    void PropertyGridViewModel::keepFavoriteProperties( const TypeInfo& type, const vector<PropertyGridGroup>& listSource, vector<PropertyGridGroup>& outListGroup ) const
    {
        PropertyGridViewModelInternal::filterGroups( listSource, type.getDisplayName(), outListGroup, [this]( const PropertyGridItem& item )
        { return isFavorite( item._pDisplay->_favoriteKey ); } );
    }

    void PropertyGridViewModel::keepModifiedProperties( const ObjectAddress instance, const ObjectAddress defaultInstance, const vector<PropertyGridGroup>& listSource,
                                                        vector<PropertyGridGroup>& outListGroup )
    {
        PropertyGridViewModelInternal::filterGroups( listSource, nullptr, outListGroup, [this, instance, defaultInstance]( const PropertyGridItem& item )
        { return isItemModified( item, instance, defaultInstance ); } );
    }

    bool PropertyGridViewModel::isItemModified( const PropertyGridItem& item, const ObjectAddress instance, const ObjectAddress defaultInstance ) const
    {
        return _target.isMixed( *item._pProperty ) || EditorDefaultObjectSubsystem::isDefaultValue( *item._pProperty, instance, defaultInstance ) == false;
    }

    void PropertyGridViewModel::toggleFavorite( string_view favoriteKey )
    {
        if ( _pFavorites == nullptr )
            return;
        (void)_pFavorites->toggle( favoriteKey );
        (void)_pFavorites->saveToFile( _pFavorites->getFilePath() ); // 실패는 saveToFile 이 경고한다
    }

    bool PropertyGridViewModel::isActionFavorite( const TypeInfo& type, const FunctionInfo& method ) const
    {
        return _pActionFavorites != nullptr && _pActionFavorites->containsMethod( type, method );
    }

    void PropertyGridViewModel::toggleActionFavorite( const TypeInfo& type, const FunctionInfo& method )
    {
        if ( _pActionFavorites == nullptr )
            return;
        (void)_pActionFavorites->toggle( PropertyGridFavorites::makeMethodKey( type, method ) );
        (void)_pActionFavorites->saveToFile( _pActionFavorites->getFilePath() ); // 실패는 saveToFile 이 경고한다
    }

    void PropertyGridViewModel::removeDefaultValued( const ObjectAddress instance, const ObjectAddress defaultInstance, vector<PropertyGridGroup>& inoutListGroup )
    {
        for ( PropertyGridGroup& group : inoutListGroup )
        {
            VectorUtil::removeIf( group._listItem, [this, instance, defaultInstance]( const PropertyGridItem& item )
            { return isItemModified( item, instance, defaultInstance ) == false; } );
        }
        VectorUtil::removeIf( inoutListGroup, []( const PropertyGridGroup& group )
        { return group._listItem.empty(); } );
    }

    // ------------------------------------------------------------------------------
    // 명령
    // ------------------------------------------------------------------------------
    void PropertyGridViewModel::setRowValue( uint32 rowID, const TaskValue& value, uint64 changeMask )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        const bool        bCompare = changeMask == 0 && pBinding != nullptr;
        if ( bCompare && PropertyGridViewModelInternal::isComponentValue( *pBinding->_pProp ) )
        {
            changeMask = PropertyGridViewModelInternal::findChangedComponents( *pBinding->_pProp, pBinding->_instance.get(), value );
            if ( changeMask == 0 )
                return; // 바뀐 성분이 없다 — 값 전체로 내면 나머지 대상의 다른 성분을 덮는다
        }
        PropertyEditRequest request;
        request._type       = PropertyEditType::SetValue;
        request._value      = value;
        request._changeMask = changeMask;
        submitEdit( rowID, std::move( request ), {} );
    }

    void PropertyGridViewModel::setRowNumber( uint32 rowID, float64 storedValue )
    {
        PropertyEditRequest request;
        request._type   = PropertyEditType::SetNumber;
        request._number = storedValue;
        submitEdit( rowID, std::move( request ), {} );
    }

    void PropertyGridViewModel::setPropertyText( uint32 rowID, string_view text, const utf8* pUndoLabel )
    {
        // 다중 편집 대상은 적용이 대상마다 같은 경로에 값 글을 쓴다 — 구간이 편집이 닿는 컴포넌트 전부를 찍으므로 되돌리기가 나머지도 돌린다.
        PropertyEditRequest request;
        request._type = PropertyEditType::SetText;
        request._text = string{ text };
        submitEdit( rowID, std::move( request ), pUndoLabel != nullptr ? string_view{ pUndoLabel } : string_view{} );
    }

    bool PropertyGridViewModel::setAssetPath( uint32 rowID, string_view path )
    {
        // 받는 종류가 아니면(없는 행 포함) 쓰지 않는다 — `AssetRef<T>` 는 대상 종류(언리얼 `TSoftObjectPtr<T>`), 경로 칸은 `FileFilter`.
        const bool bAccepted = canAcceptAssetPath( rowID, path );
        if ( bAccepted )
            setPropertyText( rowID, path, "Set Asset" );
        return bAccepted;
    }

    bool PropertyGridViewModel::canAcceptAssetPath( uint32 rowID, string_view path ) const
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        return pBinding != nullptr && PropertyGridViewModelInternal::isAssetPathAccepted( *pBinding->_pProp, pBinding->_instance.get(), path );
    }

    bool PropertyGridViewModel::canPasteText( uint32 rowID, string_view text ) const
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr || text.empty() )
            return false;
        const PropertyInfo& prop = *pBinding->_pProp;
        // 타입 핸들은 선택기만이 입력 길이다(행의 `_bPasteAllowed` 와 같은 판정).
        if ( prop._handleTargetTypeName.empty() == false )
            return false;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        if ( const EnumInfo* pEnumInfo = prop._container._pWrapper == nullptr ? getTypeRegistry().findEnum( prop._typeName ) : nullptr )
        {
            // 판정은 이름 읽기만 한다 — 적용 길(`parseTextValue`)은 모르는 이름을 경고로 남기므로, 클립보드를 칸마다 재 보는 판정이 경고를 쏟지 않게 한다.
            const bool bQuoted     = text.size() >= 2 && text.front() == '"' && text.back() == '"'; // 플래그 조합은 따옴표로 복사된다(`parseTextValue` 와 같은 규칙)
            int64      parsedValue = 0;
            return pEnumInfo->tryParseText( bQuoted ? text.substr( 1, text.size() - 2 ) : text, parsedValue );
        }
        const PropertyGridBuiltinValue* pBuiltin = prop._container._pWrapper == nullptr ? PropertyGridBuiltinValue::findBuiltin( prop._typeName.c_str() ) : nullptr;
        if ( pBuiltin == nullptr )
            return true; // 적용이 거른다 — 읽지 못하면 값은 그대로다(`PropertySerializer::applyPropertyText`)
        if ( pBuiltin->_widget == PropertyGridValueWidget::Text || pBuiltin->_widget == PropertyGridValueWidget::Name )
            return true; // 글 칸은 어떤 글이든 받는다
        // 그 C++ 타입의 기본값 사본에 읽어 본다. 사본은 이 함수의 지역 값이라 그 저장 공간에 써도 된다.
        TaskValue scratch = pBuiltin->_pMakeDefault();
        void*     pValue  = const_cast<void*>( pBuiltin->_pFindTaskValue( scratch ) );
        return pValue != nullptr && ValueSerializer::parseTextValue( MutableValueAddress{ pValue }, prop._typeName, text, context );
    }

    bool PropertyGridViewModel::tryGetObjectComponent( const hashed_string& targetTypeName, uint64 objectID, ComponentHandle& outHandle ) const
    {
        const TypeInfo*          pTargetType = PropertyGridComponentChoice::findTargetType( getTypeRegistry(), targetTypeName );
        const GameObjectManager* pManager    = _target.findOwnerManager();
        const GameObject*        pObject     = ( pTargetType != nullptr && pManager != nullptr ) ? pManager->findGameObjectByID( objectID ) : nullptr;
        if ( pObject == nullptr )
            return false;
        // `forEachComponentOfType<Component>` 은 기반 타입이라 거르지 않는다 — 선택기(`PropertyGridComponentChoice::computeHandleState`)와 같은 파생 판정을 쓴다.
        bool bFound = false;
        pObject->forEachComponent( [pTargetType, &bFound, &outHandle]( const Component* pComponent )
        {
            const TypeInfo* pType       = pComponent->getCachedTypeInfo();
            const bool      bTargetType = pType != nullptr && pType->isDerivedFrom( pTargetType );
            if ( bFound || bTargetType == false )
                return;
            outHandle = pComponent->getHandle();
            bFound    = true;
        } );
        return bFound;
    }

    void PropertyGridViewModel::resetToDefault( uint32 rowID )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return;
        if ( _target.findDefaultInstance( pBinding->_instance.get() ).get() == nullptr )
            return;
        // 기본값은 적용이 대상마다 그 대상의 원형에서 읽는다(`applyToTarget`).
        PropertyEditRequest request;
        request._type = PropertyEditType::ResetToDefault;
        submitEdit( rowID, std::move( request ), "Reset to Default" );
    }

    string PropertyGridViewModel::formatPropertyText( uint32 rowID ) const
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return string{};
        return PropertySerializer::formatPropertyText( *pBinding->_pProp, pBinding->_instance, SerializeContext::getDefault( SerializePurpose::Authoring ) );
    }

    void PropertyGridViewModel::setEnumValue( uint32 rowID, int64 value, uint64 changeMask )
    {
        // 콤보에서 고른 값은 고르는 순간 바뀐다 — 고른 항목은 팝업 창의 다른 위젯이라 한 번 쓰기 구간이 된다(다음 마감에 오른다).
        PropertyEditRequest request;
        request._type       = PropertyEditType::SetEnum;
        request._integer    = value;
        request._changeMask = changeMask;
        submitEdit( rowID, std::move( request ), {} );
    }

    void PropertyGridViewModel::submitContainerEdit( uint32 rowID, PropertyEditType type, string_view text, string_view undoLabel, string&& elementText )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr || pBinding->_pProp->_container._pWrapper == nullptr )
            return;
        PropertyEditRequest request;
        request._type        = type;
        request._text        = string{ text };
        request._elementText = std::move( elementText );
        submitEdit( rowID, std::move( request ), undoLabel );
    }

    void PropertyGridViewModel::submitKeyedElementEdit( uint32 rowID, PropertyEditType type, size_t index, string_view text, string_view undoLabel )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        string            elementText;
        if ( pBinding == nullptr || PropertyEditRequest::tryGetElementText( *pBinding->_pProp, pBinding->_pProp->getRawPointer( pBinding->_instance.get() ), index, elementText ) == false )
            return;
        submitContainerEdit( rowID, type, text, undoLabel, std::move( elementText ) );
    }

    void PropertyGridViewModel::addElement( uint32 rowID )
    {
        submitContainerEdit( rowID, PropertyEditType::AddElement, {}, "Add Element" );
    }

    void PropertyGridViewModel::clearElements( uint32 rowID )
    {
        submitContainerEdit( rowID, PropertyEditType::ClearElements, {}, "Clear Elements" );
    }

    void PropertyGridViewModel::removeMapEntry( uint32 rowID, size_t ordinal )
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        string            keyText;
        if ( pBinding == nullptr || PropertyEditRequest::tryGetMapKeyText( *pBinding->_pProp, pBinding->_pProp->getRawPointer( pBinding->_instance.get() ), ordinal, keyText ) == false )
            return;
        submitContainerEdit( rowID, PropertyEditType::RemoveMapEntry, keyText, "Remove Map Entry" );
    }

    void PropertyGridViewModel::addMapEntry( uint32 rowID, string_view keyText )
    {
        submitContainerEdit( rowID, PropertyEditType::AddMapEntry, keyText, "Add Map Entry" );
    }

    void PropertyGridViewModel::replaceKeyedElement( uint32 rowID, size_t index, string_view text )
    {
        submitKeyedElementEdit( rowID, PropertyEditType::ReplaceKeyedElement, index, text, "Edit Set Element" );
    }

    void PropertyGridViewModel::removeKeyedElement( uint32 rowID, size_t index )
    {
        submitKeyedElementEdit( rowID, PropertyEditType::RemoveKeyedElement, index, {}, "Remove Set Element" );
    }

    void PropertyGridViewModel::addKeyedElement( uint32 rowID, string_view text )
    {
        submitContainerEdit( rowID, PropertyEditType::AddKeyedElement, text, "Add Set Element" );
    }

    bool PropertyGridViewModel::tryMakeEditPath( uint32 rowID, PropertyEditPath& outPath ) const
    {
        outPath._listNode.clear();
        uint32 current = rowID;
        for ( ;; )
        {
            const RowBinding* pBinding = findValueBinding( current );
            if ( pBinding == nullptr )
                return false;
            if ( pBinding->_parentRowID == current )
            {
                outPath._root = pBinding->_pProp->_name; // 깊이 0 행
                break;
            }
            if ( pBinding->_child == nullopt )
            {
                current = pBinding->_parentRowID; // 원소가 곧 키인 시퀀스의 원소 행 — 값 자리가 부모(컨테이너 행)와 같다
                continue;
            }
            PropertyEditPath::Node node{};
            node._step = *pBinding->_child;
            switch ( *pBinding->_child )
            {
                case PropertyPathStep::Field:
                {
                    node._name = pBinding->_pProp->_name;
                    outPath._listNode.push_back( node );
                    break;
                }
                case PropertyPathStep::Element:
                {
                    node._ordinal = pBinding->_ordinal;
                    outPath._listNode.push_back( node );
                    break;
                }
                case PropertyPathStep::MapValue:
                {
                    // 그린 순번은 이 프레임에서만 뜻이 있다 — 맵 행(부모)의 컨테이너에서 키 글로 바꿔 담는다.
                    const RowBinding* pMapBinding = findValueBinding( pBinding->_parentRowID );
                    if ( pMapBinding == nullptr ||
                         PropertyEditRequest::tryGetMapKeyText( *pMapBinding->_pProp, pMapBinding->_pProp->getRawPointer( pMapBinding->_instance.get() ), pBinding->_ordinal, node._keyText ) == false )
                        return false;
                    outPath._listNode.push_back( node );
                    break;
                }
            }
            current = pBinding->_parentRowID;
        }
        VectorUtil::reverse( outPath._listNode );
        return true;
    }

    void PropertyGridViewModel::submitEdit( uint32 rowID, PropertyEditRequest&& request, string_view undoLabel )
    {
        const RowBinding* pBinding   = findValueBinding( rowID );
        const bool        bPathBuilt = pBinding != nullptr && tryMakeEditPath( rowID, request._path );
        if ( bPathBuilt == false )
            return;
        if ( _target.isSceneTarget() == false )
        {
            // 씬 밖 대상(환경설정 · 문서) — 주인 패널이 인스턴스 수명을 든다. 지금 적용하고 그 패널에 알린다.
            // 주인이 쓰기를 감싸면(`_applyEdit`) 그 안에서 쓴다. 쓰고 알리면 주인이 전 값을 잡지 못한다.
            const auto apply = [this, &request]
            { return request.applyTo( MutableObjectAddress{ _target._desc._pInstance }, *_target._desc._pType, getTypeRegistry() ) == PropertyEditResult::Applied; };
            // 중첩 필드 · 원소의 편집도 주인에게는 깊이 0 프로퍼티의 편집이다.
            const RowBinding* const   pRoot     = findValueBinding( pBinding->_rootRowID );
            const PropertyInfo* const pRootProp = pRoot != nullptr ? pRoot->_pProp : nullptr; // 적용이 행 표를 바꿔도 프로퍼티는 남는다
            const bool                bApplied  = _target._desc._applyEdit.isBound() && pRootProp != nullptr ? _target._desc._applyEdit( *pRootProp, SW_DELEGATE_LAMBDA( Delegate<bool()>, apply ) ) : apply();
            const bool                bNotifies = bApplied && pRootProp != nullptr;
            if ( bNotifies && _target._desc._onEdited.isBound() )
                _target._desc._onEdited( *pRootProp );
            return;
        }
        // 씬 대상: UI 프레임은 씬 메모리에 쓰지 않는다. 편집 구간은 지금 연다(쓰기 전 값. 앞 요청은 지난 게임 단계가 이미 적용했다).
        ensureEditSpan( *pBinding, undoLabel );
        vector<PropertyEditTarget> listOther;
        optional<SceneKey>         sceneKey{};
        _target.collectOtherTargets( listOther, sceneKey );
        PropertyGridViewModelInternal::requestSceneEdit( _target._desc._scope, _target._desc._objectID, _target._desc._componentID, sceneKey, std::move( listOther ), std::move( request ) );
    }

    void PropertyGridViewModel::ensureEditSpan( const RowBinding& binding, string_view label )
    {
        if ( _target.isSceneTarget() == false || EditorPlaySessionSubsystem::getUIState().allowsSceneEdits() == false )
            return;
        // 구간 단위는 깊이 0 프로퍼티다 — 중첩 필드 · 원소 편집도 대상마다 그 프로퍼티의 값 글을 찍고 되돌릴 때 대상마다 제 값 글을 쓴다.
        const RowBinding* pRoot = findValueBinding( binding._rootRowID );
        if ( pRoot == nullptr )
            return;
        const PropertyInfo&             rootProp = *pRoot->_pProp;
        const PropertyGridBuiltinValue* pBuiltin = PropertyGridBuiltinValue::findBuiltin( rootProp._typeName.c_str() );
        if ( pBuiltin != nullptr && static_cast<ReflectBuiltinIndex>( pBuiltin->_index ) == ReflectBuiltinIndex::katomic_bool )
            return; // 다른 스레드가 쓰는 값이라 되돌리기에 넣지 않는다(되돌리면 런타임이 쓴 값을 덮는다)
        if ( _editSpans.isHeld( pRoot->_key ) )
            return; // 끄는 중 — 연 때 찍은 값이 이 구간의 "편집 전" 이다
        const string undoLabel = label.empty() ? PropertyGridLayout::makeUndoLabel( PropertyGridLayout::getPropertyLabel( rootProp ).c_str() ) : string{ label };
        _editSpans.open( pRoot->_key, PropertyEditTransactionSet::Transaction::captureProperty( *_target._pObject, _target._pComponent, rootProp, _target._desc._collectEditTargets, undoLabel ) );
    }

    void PropertyGridViewModel::touchRow( uint32 rowID )
    {
        const RowBinding* pBinding = findBinding( rowID );
        const RowBinding* pRoot    = pBinding != nullptr ? findBinding( pBinding->_rootRowID ) : nullptr;
        if ( pRoot != nullptr )
            _editSpans.touch( pRoot->_key );
    }

    void PropertyGridViewModel::trackComponentRegion( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, bool bActive, string_view label )
    {
        if ( bActive == false || EditorPlaySessionSubsystem::getUIState().allowsSceneEdits() == false )
            return;
        // 행 키(`_key`)와 겹치지 않게 영역 씨앗을 섞는다.
        static constexpr uint64 kRegionSeed = 0x5245474E494F4E00ull;
        const uint64            key         = Hash::compute<HashAlgorithm::Local>( kRegionSeed, static_cast<uint64>( scope ), objectID, componentID );
        if ( _editSpans.isHeld( key ) )
        {
            _editSpans.touch( key );
            return;
        }
        GameObject* pObject    = findGameObject( scope, objectID );
        Component*  pComponent = pObject != nullptr ? pObject->findComponentByID( componentID ) : nullptr;
        if ( pComponent == nullptr )
            return;
        const string undoLabel = PropertyGridLayout::makeUndoLabel( string{ label }.c_str() );
        _editSpans.open( key, PropertyEditTransactionSet::Transaction::captureComponent( *pComponent, undoLabel ) );
        _editSpans.touch( key );
    }

    void PropertyGridViewModel::endFrame()
    {
        vector<PropertyEditTransactionSet::Transaction> listClosed;
        _editSpans.collectClosed( listClosed );
        if ( listClosed.empty() )
            return;
        // 마감도 게임 단계다 — 이번 프레임의 쓰기 요청 뒤에 서서(요청 순서) 쓰기가 적용된 다음 지금 값과 견준다. 끌기 한 번이 되돌리기 한 단계다.
        EditorSubsystem::getInEditorScope<EditorCommandSubsystem>().requestSceneEdit( [listClosed = std::move( listClosed )]( EditorTransaction& transaction )
        {
            vector<PropertyEditTransactionSet::Transaction> listSpan = listClosed;
            PropertyEditTransactionSet::Transaction::commit( transaction, listSpan );
        } );
    }

    void PropertyGridViewModel::invokeMethod( const FunctionInfo& method, const vector<ReflectedValue>& listArgument )
    {
        if ( _target.isBound() == false )
            return;
        if ( _target.isSceneTarget() == false )
        {
            // 씬 밖 대상(환경설정 구조체 등) — 주인 패널이 수명을 들고 되돌리기 대상이 없다. 지금 부른다.
            _pLastInvokeResult->begin( method._name );
            ReflectedValue          returnValue;
            const ReflectCallResult result = ReflectionInvoke::callByName( *_target._desc._pType, _target._desc._pInstance, method._hashName, listArgument, &returnValue );
            _pLastInvokeResult->record( result, returnValue );
            return;
        }
        // 씬 대상 — UI 프레임은 씬을 바꾸는 호출을 하지 않는다. 게임 단계가 부르고 결과 칸에 둔다.
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "Call %#", method._name.c_str() );
        vector<PropertyEditTarget> listOther;
        optional<SceneKey>         sceneKey{};
        _target.collectOtherTargets( listOther, sceneKey );
        PropertyGridViewModelInternal::requestInvoke( _target._desc._scope, _target._desc._objectID, _target._desc._componentID, sceneKey, std::move( listOther ), method._hashName,
                                                      textBuilder.toString(), listArgument, _pLastInvokeResult );
    }

    bool PropertyGridViewModel::isEventBound( const EventInfo& event ) const
    {
        return _target.isBound() && ReflectionInvoke::isEventBound( event, _target._desc._pInstance );
    }

    void PropertyGridViewModel::broadcastEvent( const EventInfo& event )
    {
        if ( _target.isBound() == false )
            return;
        if ( _target.isSceneTarget() == false )
        {
            (void)ReflectionInvoke::broadcastEvent( event, _target._desc._pInstance, {} ); // 씬 밖 대상 — 주인 패널이 수명을 든다
            return;
        }
        PropertyGridViewModelInternal::requestBroadcast( _target._desc._scope, _target._desc._objectID, _target._desc._componentID, event._name );
    }

    // ------------------------------------------------------------------------------
    // 값 모음
    // ------------------------------------------------------------------------------
    bool PropertyGridViewModel::tryCollectAssetEntries( uint32 rowID, vector<EditorAssetIndexEntry>& outListEntry ) const
    {
        outListEntry.clear();
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return true;
        // 에디터의 에셋 색인에서 읽는다 — 팝업을 열 때마다 콘텐츠 트리를 걷지 않는다. 색인이 차기 전이면 팝업이 기다린다.
        if ( EditorAssetClassifier::tryCollectIndexedEntries( EditorPaths::getAssetPaths(), outListEntry ) == false )
            return false;
        // 받는 종류만 남긴다 — 고른 뒤 쓰기(`setAssetPath`)와 같은 술어다.
        const PropertyInfo& prop      = *pBinding->_pProp;
        const void*         pInstance = pBinding->_instance.get();
        VectorUtil::removeIf( outListEntry, [&prop, pInstance]( const EditorAssetIndexEntry& entry )
        { return PropertyGridViewModelInternal::isAssetPathAccepted( prop, pInstance, entry._path ) == false; } );
        return true;
    }

    bool PropertyGridViewModel::requestCatalogKeyEntries( uint32 rowID ) const
    {
        const RowBinding* pBinding = findValueBinding( rowID );
        if ( pBinding == nullptr )
            return false;
        // 어느 카탈로그인지는 쿠커와 같은 표가 정한다(언리얼 `FDataTableRowHandle` 의 행 고르기가 표를 묻는 자리) — 코드가 따로 경로를 적지 않는다.
        const string&               tag     = pBinding->_pProp->_metadata->_catalogKeyTag;
        const DataCatalogKeyTarget* pTarget = DataCatalogKeyTable::makeBuilt().findKeyTarget( tag );
        if ( pTarget == nullptr )
            return false;
        // 데이터 XML 을 모두 읽는 일이다. 콘텐츠(참조 표 포함)가 그대로면 지난번 결과를 쓴다(언리얼 에셋 레지스트리가 색인을 들고 있다가 바뀐 파일만 다시 읽는 것과 같은 자리).
        const AssetHotReloadSubsystem* pHotReload    = EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>();
        const uint64                   contentSerial = pHotReload != nullptr ? pHotReload->getContentChangeSerial() : 0;
        CatalogKeyCache&               cache         = _catalogKeyCache;
        const bool                     bSameRequest  = cache._contentChangeSerial == contentSerial && cache._tag == tag;
        const bool                     bKept         = cache._bValid || cache._bReading; // 감시가 없으면 `_bValid` 가 거짓이라 늘 다시 읽는다
        if ( bSameRequest && bKept )
            return true;
        cache._bValid              = false;
        cache._bReading            = true;
        cache._tag                 = tag;
        cache._contentChangeSerial = contentSerial;
        cache._listID.clear();
        if ( _pCatalogKeyJob == nullptr )
            _pCatalogKeyJob = make_unique<PropertyGridCatalogKeyJob>();
        _pCatalogKeyJob->start<&PropertyGridCatalogKeyInput::collect>(
            "PropertyGridCatalogKeys", PropertyGridCatalogKeyInput{ EditorAssetScanInput::capture(), AssetPaths::getScratchFolderPath(), pTarget } );
        return true;
    }

    bool PropertyGridViewModel::takeCatalogKeyEntries( vector<string>& outListID ) const
    {
        CatalogKeyCache& cache = _catalogKeyCache;
        if ( cache._bReading )
        {
            const AsyncLoadState state = _pCatalogKeyJob->take( cache._listID );
            if ( state == AsyncLoadState::Pending )
                return false;
            cache._bReading = false;
            cache._bValid   = state == AsyncLoadState::Ready && EditorSubsystem::findSubsystem<AssetHotReloadSubsystem>() != nullptr;
        }
        outListID = cache._listID;
        return true;
    }

    expected<string, string> PropertyGridViewModel::describeComponentHandle( const hashed_string& targetTypeName, const ComponentHandle& handle, PropertyGridHandleState& outState ) const
    {
        const TypeInfo*          pTargetType = PropertyGridComponentChoice::findTargetType( getTypeRegistry(), targetTypeName );
        const GameObjectManager* pManager    = _target.findOwnerManager();
        if ( pTargetType == nullptr || pManager == nullptr )
        {
            fixed_string<constant::buffer::kMax512> text;
            if ( pTargetType == nullptr )
                formatstring( text, "(unknown component type '%#')", targetTypeName.c_str() );
            else
                formatstring( text, "(no scene: cannot pick a component)" );
            return unexpected<string>( text.c_str() );
        }
        outState = PropertyGridComponentChoice::computeHandleState( *pManager, *pTargetType, handle );
        return PropertyGridComponentChoice::makePreview( *pManager, handle, outState );
    }

    void PropertyGridViewModel::collectComponentChoices( const hashed_string& targetTypeName, vector<PropertyGridComponentChoice>& outListChoice ) const
    {
        outListChoice.clear();
        const TypeInfo*          pTargetType = PropertyGridComponentChoice::findTargetType( getTypeRegistry(), targetTypeName );
        const GameObjectManager* pManager    = _target.findOwnerManager();
        if ( pTargetType != nullptr && pManager != nullptr )
            PropertyGridComponentChoice::collectChoices( *pManager, *pTargetType, outListChoice );
    }

    void PropertyGridViewModel::collectEnumChoices( const hashed_string& enumTypeName, vector<PropertyEnumChoice>& outListChoice ) const
    {
        outListChoice.clear();
        const EnumInfo* pEnumInfo = getTypeRegistry().findEnum( enumTypeName );
        if ( pEnumInfo == nullptr )
            return;
        // 선언 순서로 보이고 `Count` 표식은 선택지가 아니다(`EnumInfo::_listEnumerator`). `ENUMERATOR( Hidden )` 은 숨기고 표시 이름은 현지화한 글이다.
        for ( const EnumInfo::EnumeratorInfo& enumerator : pEnumInfo->_listEnumerator )
        {
            const EnumeratorEditorMetadata& display = pEnumInfo->findEnumeratorEditorMetadata( enumerator._name );
            if ( display._bHidden != SW_FALSE )
                continue;
            const string label = display._displayName.empty() ? string( enumerator._name.toString() ) : string( LocalizedText::findEnum( pEnumInfo, enumerator._value ) );
            outListChoice.push_back( PropertyEnumChoice{ enumerator._name, label, EditorDataLocalization::findEnumTooltip( pEnumInfo, enumerator._value ), enumerator._value } );
        }
    }

    bool PropertyGridViewModel::collectNameChoices( const hashed_string& source, const hashed_string& current, vector<hashed_string>& outListName )
    {
        outListName.clear();
        if ( PropertyNameSource::collectNames( source, outListName ) == false )
            return false;
        if ( current.empty() == false )
            VectorUtil::addUnique( outListName, current );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 창구
    // ------------------------------------------------------------------------------
    GameObject* PropertyGridViewModel::findGameObject( EditorPropertyGridScope scope, uint64 objectID )
    {
        return editor::EditorSceneUtil::findObjectInScene( PropertyGridViewModelInternal::findScene( scope ), objectID );
    }

    PropertyDrawerSubsystem& PropertyGridViewModel::getPropertyDrawerSubsystem()
    {
        return editor::EditorSubsystem::getSubsystem<PropertyDrawerSubsystem>();
    }

    const TypeRegistry& PropertyGridViewModel::getTypeRegistry()
    {
        return editor::EditorSubsystem::getSubsystem<TypeRegistry>();
    }
} // namespace sw::editor
