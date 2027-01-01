#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    // ------------------------------------------------------------------------------
    // 구간 표
    // ------------------------------------------------------------------------------
    void PropertyEditTransactionSet::open( uint64 key, Transaction&& span )
    {
        closeHeld();
        _held         = std::move( span );
        _heldKey      = key;
        _bHasHeld     = SW_TRUE;
        _bHeldTouched = SW_FALSE;
    }

    void PropertyEditTransactionSet::touch( uint64 key )
    {
        if ( isHeld( key ) )
            _bHeldTouched = SW_TRUE;
    }

    void PropertyEditTransactionSet::collectClosed( vector<Transaction>& outListClosed )
    {
        // 이번 프레임에 위젯이 활성이 아니었다 — 풀렸거나(놓은 프레임의 쓰기까지 담았다), 사라졌거나(해제를 받을 수 없다), 한 번 쓰기였다.
        if ( _bHasHeld != SW_FALSE && _bHeldTouched == SW_FALSE )
            closeHeld();
        _bHeldTouched = SW_FALSE;
        outListClosed = std::move( _listClosed );
        _listClosed.clear();
    }

    void PropertyEditTransactionSet::closeHeld()
    {
        if ( _bHasHeld == SW_FALSE )
            return;
        _listClosed.push_back( std::move( _held ) );
        _held     = Transaction{};
        _heldKey  = 0;
        _bHasHeld = SW_FALSE;
    }

    // ------------------------------------------------------------------------------
    // 찍기 · 기록
    // ------------------------------------------------------------------------------
    namespace
    {
        struct PropertyEditTargetInternal
        {
            /**
             * @brief 인스턴스 @p pInstance 의 프로퍼티 @p prop 값을 바이트로 담습니다. 담을 수 없는 값이면 비어 있습니다.
             * @details 값 글로 담지 않는다 — 컨테이너의 글은 원소 수(`[n]`)뿐이라 원소 편집이 같은 값으로 보이고 되읽지도 못한다. 소유 포인터 목록은 되돌리면 컴포넌트를 새로 만들어 뺀다.
             */
            static optional<vector<uint8>> captureValue( const PropertyInfo& prop, const void* pInstance )
            {
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                if ( PropertySerializer::isOwnedPointerContainer( prop ) || PropertySerializer::canCarryProperty( prop, context ) == false )
                    return nullopt;
                vector<uint8> bytes;
                if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ pInstance }, bytes, context ) == false )
                    return nullopt;
                return bytes;
            }

            /** @brief 컴포넌트 @p pComponent(nullptr 이면 @p owner 자신)의 @p prop 을 구간 대상으로 더합니다. 값을 담을 수 없으면 더하지 않고 false 입니다. */
            static bool appendTarget( PropertyEditTransactionSet::Transaction& span, const GameObject& owner, const Component* pComponent, const PropertyInfo& prop )
            {
                const void*             pInstance = pComponent != nullptr ? static_cast<const void*>( pComponent ) : static_cast<const void*>( &owner );
                optional<vector<uint8>> before    = captureValue( prop, pInstance );
                if ( before.has_value() == false )
                    return false;
                span._listTarget.push_back( PropertyEditTarget::make( owner, pComponent ) );
                span._listPath.push_back( string{ prop._name.c_str() } );
                span._listBefore.push_back( std::move( *before ) );
                return true;
            }

            /** @brief 단계 하나의 값 표 — 같은 값은 한 벌만 든다(다중 선택은 대개 값이 하나다). */
            struct ValueTable
            {
                vector<vector<uint8>>         _listValue;
                vector<uint32>                _listIndex;
                unordered_map<string, uint32> _mapIndex; ///< 값 바이트 그대로가 열쇠다

                void add( const vector<uint8>& value )
                {
                    const string key( reinterpret_cast<const utf8*>( value.data() ), value.size() );
                    const auto [iter, bInserted] = _mapIndex.try_emplace( key, static_cast<uint32>( _listValue.size() ) );
                    if ( bInserted )
                        _listValue.push_back( value );
                    _listIndex.push_back( iter->second );
                }
            };

            /** @brief 구간 @p span 의 바뀐 대상 가운데 경로가 @p path 인 것을 한 명령으로 거래 @p transaction 에 남깁니다. */
            static void recordPath( EditorTransaction& transaction, const PropertyEditTransactionSet::Transaction& span, const vector<size_t>& listChanged,
                                    const vector<vector<uint8>>& listAfter, const string& path )
            {
                vector<PropertyEditTarget> listTarget;
                ValueTable                 before;
                ValueTable                 after;
                GameObject*                pRecordOwner = nullptr;
                for ( size_t changed = 0; changed < listChanged.size(); ++changed )
                {
                    const size_t index = listChanged[changed];
                    if ( span._listPath[index] != path )
                        continue;
                    listTarget.push_back( span._listTarget[index] );
                    before.add( span._listBefore[index] );
                    after.add( listAfter[changed] );
                    if ( pRecordOwner == nullptr )
                        pRecordOwner = span._listTarget[index].findObject( span._sceneKey );
                }
                if ( pRecordOwner == nullptr )
                    return; // 찾았으면 키가 있다
                const SceneKey        sceneKey = *span._sceneKey;
                CommandStack::Command command{};
                command._label = span._label;
                command._undo  = SW_UNDO_STEP( PropertyEditTargetInternal::applyPropertyValue, sceneKey, path, listTarget, before._listValue, before._listIndex );
                command._redo  = SW_UNDO_STEP( PropertyEditTargetInternal::applyPropertyValue, sceneKey, path, listTarget, after._listValue, after._listIndex );
                transaction.recordObjectCommand( *pRecordOwner, std::move( command ) );
            }

            /** @brief 값 자리 — 컴포넌트(지역 id 가 있으면)나 오브젝트와 그 프로퍼티입니다. 없으면 `_pProp` 가 nullptr 입니다. */
            struct Slot
            {
                Component*          _pComponent{ nullptr };
                void*               _pInstance{ nullptr };
                const PropertyInfo* _pProp{ nullptr };
            };

            static Slot findSlot( GameObject& object, const PropertyEditTarget& target, string_view propertyPath )
            {
                Slot            slot;
                const TypeInfo* pType = nullptr;
                slot._pInstance       = target.findInstance( object, slot._pComponent, pType );
                if ( slot._pInstance != nullptr && pType != nullptr )
                    slot._pProp = pType->findProperty( hashed_string( propertyPath ) );
                return slot;
            }

            /**
             * @brief 되돌리기 · 다시 하기가 함께 쓰는 데이터 단계입니다 — 씬 @p sceneKey 의 대상마다 프로퍼티 @p propertyPath 에 값(@p listValue 의 `listValueIndex[i]` 번째)을 쓰고
             *        모델의 쓰기 길대로 알립니다(`onPropertyChanged` · 맵 검사).
             * @details 대상을 못 찾으면 그 대상만 건너뛴다(언리얼 트랜잭션 · `ObjectSnapshot::restore` 와 같다). 단계를 실행하는 스택에 오브젝트 편집을 알린다(선택 · dirty).
             */
            static void applyPropertyValue( UndoStepContext& context, SceneKey sceneKey, const string& propertyPath, vector<PropertyEditTarget> listTarget, vector<vector<uint8>> listValue, vector<uint32> listValueIndex )
            {
                if ( listTarget.size() != listValueIndex.size() )
                {
                    SW_LOG_WARNING_ID( "PropertyEditStep.CountMismatch", "Undo/redo property step has %# targets and %# values - skipped", listTarget.size(), listValueIndex.size() );
                    return;
                }
                const Scene* pScene = EditorSceneUtil::findSceneByKey( sceneKey );
                for ( size_t index = 0; index < listTarget.size(); ++index )
                {
                    const uint32 valueIndex = listValueIndex[index];
                    GameObject*  pObject    = EditorSceneUtil::findObjectInScene( pScene, listTarget[index]._objectID );
                    const bool   bApplied   = pObject != nullptr && valueIndex < listValue.size() && listTarget[index].applyTo( *pObject, propertyPath, listValue[valueIndex] );
                    if ( bApplied == false )
                        continue;
                    context._stack.notifyObjectEdit( CommandStack::ObjectEditEvent{ pObject->getObjectID(), ObjectEditType::Modified } );
                }
            }
        };
    } // namespace

    PropertyEditTransactionSet::Transaction PropertyEditTransactionSet::Transaction::captureProperty( const GameObject& owner, const Component* pComponent, const PropertyInfo& prop,
                                                                                                      const Delegate<void( vector<Component*>& )>& collectEditTargets, string_view label )
    {
        Transaction span;
        span._sceneKey = PropertyEditTarget::findSceneKey( owner );
        span._label    = string{ label };
        vector<Component*> listComponent;
        if ( collectEditTargets.isBound() )
            collectEditTargets( listComponent );
        bool bCaptured = true;
        if ( listComponent.empty() )
            bCaptured = PropertyEditTargetInternal::appendTarget( span, owner, pComponent, prop );
        span._listTarget.reserve( listComponent.size() );
        span._listPath.reserve( listComponent.size() );
        span._listBefore.reserve( listComponent.size() );
        for ( const Component* pEdited : listComponent )
        {
            if ( pEdited != nullptr )
                bCaptured = PropertyEditTargetInternal::appendTarget( span, pEdited->getOwner(), pEdited, prop ) && bCaptured;
        }
        if ( bCaptured == false )
            SW_LOG_WARNING_ID( "PropertyEditStep.CouldNotCapture", "'%#' 은 되돌릴 수 없습니다 - %# 의 값을 담지 못합니다", span._label, prop._name.c_str() );
        return span;
    }

    PropertyEditTransactionSet::Transaction PropertyEditTransactionSet::Transaction::captureComponent( const Component& component, string_view label )
    {
        Transaction span;
        span._label             = string{ label };
        const GameObject& owner = component.getOwner();
        const TypeInfo*   pType = component.getTypeInfo();
        if ( pType == nullptr )
            return span;
        span._sceneKey = PropertyEditTarget::findSceneKey( owner );
        for ( const PropertyInfo& prop : pType->getProperties() )
        {
            // 확장이 고치는 것은 저작 값이다. 실행 중 버퍼(저장하지 않는 컨테이너)까지 담으면 틱이 바꾼 내용이 이 편집의 되돌리기에 섞인다.
            const bool bRuntimeBuffer = prop._bIsContainer == SW_TRUE && prop._metadata->isAuthored() == false;
            if ( bRuntimeBuffer == false )
                (void)PropertyEditTargetInternal::appendTarget( span, owner, &component, prop ); // 담을 수 없는 칸은 구간에서 빠진다
        }
        return span;
    }

    void PropertyEditTransactionSet::Transaction::commit( EditorTransaction& transaction, vector<Transaction>& inoutListSpan )
    {
        if ( inoutListSpan.empty() )
            return;
        // 구간은 정지 상태에서만 열린다(`ensureEditSpan`). 끝에서 `Record` 가 아니면 끄는 중에 플레이가 시작됐거나 베이크가 잠근 것이다.
        // 길은 바뀐 값이 있을 때만 묻는다. 잠금 거절 이유는 `routeSceneEdit` 가, 잃은 편집은 아래 오류가 남긴다(기즈모 · 모양 손잡이 끌기 끝과 같다).
        optional<EditorSceneEditRoute> route;
        for ( const Transaction& span : inoutListSpan )
        {
            vector<size_t>        listChanged;
            vector<vector<uint8>> listAfter;
            vector<string>        listPath; // 바뀐 대상의 경로(겹치지 않게) — 확장 영역만 여럿이다
            for ( size_t index = 0; index < span._listTarget.size(); ++index )
            {
                // 그 사이 사라진 대상(지웠거나 미리보기 창을 닫았다)은 빠진다 — 되돌릴 곳이 없다.
                GameObject* pObject = span._listTarget[index].findObject( span._sceneKey );
                if ( pObject == nullptr )
                    continue;
                optional<vector<uint8>> after = span._listTarget[index].captureValue( *pObject, span._listPath[index] );
                if ( after.has_value() == false || *after == span._listBefore[index] )
                    continue;
                listChanged.push_back( index );
                listAfter.push_back( std::move( *after ) );
                VectorUtil::addUnique( listPath, span._listPath[index] );
            }
            if ( listChanged.empty() )
                continue;
            if ( route.has_value() == false )
                route = EditorPlaySessionSubsystem::routeSceneEdit( span._label.c_str() );
            if ( *route != EditorSceneEditRoute::Record )
            {
                SW_LOG_ERROR_ID( "PropertyGrid.EditNotRecorded", "'%#' changed %# value(s) but no undo step was recorded (%#)", span._label, listChanged.size(),
                                 EditorPlaySessionSubsystem::describeUnrecordedRoute( *route ) );
                continue;
            }
            for ( const string& path : listPath )
            {
                PropertyEditTargetInternal::recordPath( transaction, span, listChanged, listAfter, path );
            }
        }
        inoutListSpan.clear();
    }

    void* PropertyEditTarget::findInstance( GameObject& object, Component*& pOutComponent, const TypeInfo*& pOutType ) const
    {
        pOutComponent = nullptr;
        pOutType      = nullptr;
        if ( _componentLocalID == 0 )
        {
            pOutType = object.getTypeInfo();
            return &object;
        }
        for ( Component* pComponent : object.getComponents() )
        {
            if ( pComponent != nullptr && ComponentStableKey::getLocalID( pComponent ) == _componentLocalID )
            {
                pOutComponent = pComponent;
                pOutType      = pComponent->getTypeInfo();
                return pComponent;
            }
        }
        return nullptr;
    }

    PropertyEditTarget PropertyEditTarget::make( const GameObject& owner, const Component* pComponent )
    {
        PropertyEditTarget target;
        target._objectID         = owner.getObjectID();
        target._componentLocalID = pComponent != nullptr ? ComponentStableKey::getLocalID( pComponent ) : 0;
        return target;
    }

    bool PropertyEditTarget::applyTo( GameObject& object, string_view propertyPath, const vector<uint8>& value ) const
    {
        const PropertyEditTargetInternal::Slot slot = PropertyEditTargetInternal::findSlot( object, *this, propertyPath );
        if ( slot._pProp == nullptr )
            return false;
        if ( PropertySerializer::applyPropertyBinary( *slot._pProp, MutableObjectAddress{ slot._pInstance }, value.data(), value.size(), SerializeContext::getDefault( SerializePurpose::Authoring ) ) !=
             FieldReadResult::Read )
        {
            SW_LOG_WARNING_ID( "PropertyEditStep.CouldNotApply", "Undo/redo could not apply the recorded value to %# of '%#'", propertyPath, object.getName().c_str() );
            return false;
        }
        notifyEdited( object, slot._pComponent, slot._pProp->getPropertyName() );
        return true;
    }

    void PropertyEditTarget::notifyEdited( GameObject& object, Component* pComponent, PropertyName propertyName )
    {
        if ( pComponent != nullptr )
            pComponent->onPropertyChanged( propertyName );
        else
            object.onPropertyChanged( propertyName );
        (void)ObjectValidation::reportGameObject( object, false );
    }

    optional<vector<uint8>> PropertyEditTarget::captureValue( GameObject& object, string_view propertyPath ) const
    {
        const PropertyEditTargetInternal::Slot slot = PropertyEditTargetInternal::findSlot( object, *this, propertyPath );
        if ( slot._pProp == nullptr )
            return nullopt;
        return PropertyEditTargetInternal::captureValue( *slot._pProp, slot._pInstance );
    }

    optional<SceneKey> PropertyEditTarget::findSceneKey( const GameObject& object )
    {
        const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return nullopt;
        return pSceneManager->findSceneKeyOf( object.getManager() );
    }

    GameObject* PropertyEditTarget::findObject( const optional<SceneKey>& sceneKey ) const
    {
        return sceneKey.has_value() ? EditorSceneUtil::findObjectInScene( EditorSceneUtil::findSceneByKey( *sceneKey ), _objectID ) : nullptr;
    }
} // namespace sw::editor
