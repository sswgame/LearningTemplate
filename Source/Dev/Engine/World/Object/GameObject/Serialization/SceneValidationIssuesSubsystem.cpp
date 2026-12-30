/**
 * @file SceneValidationIssuesSubsystem.cpp
 * @brief 오브젝트 검증 창구(`IObjectValidator`)의 구현과 월드의 결과 표(`SceneValidationIssuesSubsystem`)입니다. EngineDev 라 배포 구성은 짓지 않는다(입구 `ObjectValidation` 은 엔진 헤더의 인라인 함수).
 */
#include "pch.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/IObjectValidator.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 엔진이 로드 · 저장 · 플레이 시작 · 오브젝트 소멸에서 부르는 오브젝트 검증입니다(상태가 없다). */
        class ObjectValidator final : public IObjectValidator
        {
        private:
            /**
             * @brief 빈 필수 이름 칸(`PROPERTY( Required )` 의 이름 · 경로 형식)마다 @p onEmpty 를 부르고 그 수를 돌려줍니다.
             * @details 에디터 저장은 빈 칸도 속성으로 적어 "적힌" 것이 되지만, 다음 로드의 필수 칸 검사(`PropertyConstraints::isRequiredValueMissing`)는 빈 이름을 빠진 것으로 본다.
             *          저장 · 인스펙터 · 맵 점검이 같은 검증을 지나므로 여기서 미리 알린다. 판정은 로드와 같은 형식 목록(`isNameValueType`)이다.
             */
            template <typename TOnEmpty>
            static uint32 forEachEmptyRequiredName( const TypeInfo& typeInfo, const Component* pComp, TOnEmpty onEmpty )
            {
                if ( typeInfo.hasDerivedFlags() == false || typeInfo.hasRequiredProperty() == false )
                    return 0; // 레지스트리 밖 사본(테스트 목)은 필수 칸 판정이 없다
                uint32                  issueCount = 0;
                const SerializeContext& serialize  = SerializeContext::getDefault( SerializePurpose::Authoring );
                for ( const PropertyInfo& prop : typeInfo.getProperties() )
                {
                    const bool bRequiredScalar = prop._metadata->hasFlag( PropertyMetadataFlag::Required ) && prop._bIsContainer != SW_TRUE;
                    if ( bRequiredScalar == false || PropertyConstraints::isNameValueType( prop._typeName ) == false )
                        continue;
                    StringBuilder<constant::buffer::kMax8192> text;
                    ValueSerializer::valueToText( text, ValueAddress{ prop.getRawPointer( static_cast<const void*>( pComp ) ) }, prop._typeName, serialize );
                    const string_view written = text.view();
                    if ( PropertyConstraints::isRequiredValueMissing( prop, true, &written ) == false )
                        continue;
                    onEmpty( prop );
                    ++issueCount;
                }
                return issueCount;
            }

        public:
            uint32 validateGameObject( const GameObject& object, ValidationContext& context ) const override
            {
                context.setSource( object.getObjectID(), object.getName().view() );
                const TypeRegistry& registry   = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
                uint32              issueCount = 0;
                for ( const Component* pComp : object.getComponents() )
                {
                    const TypeInfo* pType = ( pComp != nullptr && pComp->isPendingDestroy() == false ) ? pComp->getTypeInfo() : nullptr;
                    if ( pType == nullptr )
                        continue;
                    context.setSourceComponent( pComp->getComponentID() ); // 같은 타입 컴포넌트가 둘이면 맵 검사 고침이 첫째에 갔다
                    issueCount += forEachEmptyRequiredName( *pType, pComp, [&context, pType]( const PropertyInfo& prop )
                    {
                        context.setScope( pType->_name, prop._name );
                        context.addWarning( "required name is empty - write it in the prefab or scene (the next load fails: Serialization.RequiredMissing)" );
                    } );
                    if ( ReflectionValidation::hasValidator( *pType, registry ) == false )
                        continue;
                    issueCount += ReflectionValidation::validateObject( *pType, pComp, context, registry );
                }
                context.setSourceComponent( 0 ); // 부르는 쪽이 이어 적는 결과가 마지막 컴포넌트에 붙지 않게
                return issueCount;
            }

            uint32 reportGameObject( const GameObject& object, const bool bLog ) const override
            {
                ValidationContext        context;
                const uint32             issueCount = validateGameObject( object, context );
                GameObjectManager* const pManager   = object.getMutableManager();
                // 결과는 오브젝트가 사는 월드의 표다. 매니저 밖에서 만든 오브젝트는 둘 월드가 없어 결과 수만 돌려준다(로그는 아래가 남긴다).
                if ( pManager != nullptr )
                    pManager->getSubsystem<SceneValidationIssuesSubsystem>().replaceIssues( object.getObjectID(), context.getIssues() );
                if ( bLog )
                {
                    for ( const ValidationIssue& issue : context.getIssues() )
                    {
                        // id 가 있어 시나리오가 `<ExpectLog id="ObjectValidation.Issue">` 로 선언한다 — 문구는 오브젝트 · 속성마다 조립돼 본문 전체 일치로는 선언할 수 없다.
                        SW_LOG_WARNING_ID( "ObjectValidation.Issue", "Validation %# on '%#' (%#%#%#): %#", issue._severity == LogLevel::Error ? "error" : "warning", issue._sourceLabel.c_str(),
                                           issue._typeName.c_str(), issue._propertyName.empty() ? "" : "::", issue._propertyName.c_str(), issue._message.c_str() );
                    }
                }
                return issueCount;
            }

            uint32 reportEmptyRequired( const Component& component ) const override
            {
                const TypeInfo* pType = component.getTypeInfo();
                if ( pType == nullptr )
                    return 0;
                return forEachEmptyRequiredName( *pType, &component, [&component, pType]( const PropertyInfo& prop )
                {
                    SW_LOG_ERROR_ID( "ObjectValidation.RequiredEmptyAtBeginPlay", "%# on '%#' begins play with its required property %# empty - fill it where the component is added",
                                     pType->_name.c_str(), component.getOwnerName().c_str(), prop._name.c_str() );
                } );
            }

            void removeGameObjectIssues( GameObjectManager* const pManager, const uint64 objectID ) const override
            {
                // 표는 자기 월드의 것이다 — 매니저가 소멸하는 중이어도 서비스는 오브젝트보다 늦게 내려가므로(저장소를 먼저 비운다) 아직 있다.
                SceneValidationIssuesSubsystem* const pIssues = pManager != nullptr ? pManager->getSceneScope().find<SceneValidationIssuesSubsystem>() : nullptr;
                if ( pIssues != nullptr )
                    pIssues->removeSource( objectID );
            }
        };

        const ObjectValidator                s_objectValidator{};
        const IObjectValidator::AutoRegister s_objectValidatorAutoRegister{ &s_objectValidator };
    } // namespace

    SW_SCENE_SUBSYSTEM( SceneValidationIssuesSubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure } ) )

    SceneValidationIssuesSubsystem::SceneValidationIssuesSubsystem( GameObjectManager& /*manager*/ )
    {
    }

    void SceneValidationIssuesSubsystem::update( GameSeconds /*deltaTime*/ )
    {
    }

    void SceneValidationIssuesSubsystem::onSceneCleared()
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _mapIssueBySource.empty() == false )
            _revision.fetch_add( 1, std::memory_order_acq_rel );
        _mapIssueBySource.clear();
        _issueCount = 0;
    }

    void SceneValidationIssuesSubsystem::replaceIssues( const uint64 sourceID, const vector<ValidationIssue>& listIssue )
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         foundIt     = _mapIssueBySource.find( sourceID );
        const bool         bRemovedAny = foundIt != _mapIssueBySource.end();
        if ( bRemovedAny )
        {
            _scannedIssueCount.add( foundIt->second.size() );
            // 인스펙터 편집은 프레임마다 다시 검증한다 — 같은 결과면 번호를 올리지 않아 맵 검사 패널이 목록을 다시 모으지 않는다.
            if ( foundIt->second == listIssue )
                return;
            _issueCount -= static_cast<uint32>( foundIt->second.size() );
            _mapIssueBySource.erase( foundIt );
        }
        if ( listIssue.empty() == false )
        {
            vector<ValidationIssue>& listStored = _mapIssueBySource[sourceID];
            listStored                          = listIssue;
            for ( ValidationIssue& issue : listStored )
            {
                issue._sourceID = sourceID;
            }
            _issueCount += static_cast<uint32>( listStored.size() );
        }
        if ( bRemovedAny || listIssue.empty() == false )
            _revision.fetch_add( 1, std::memory_order_acq_rel );
    }

    void SceneValidationIssuesSubsystem::removeSource( const uint64 sourceID )
    {
        replaceIssues( sourceID, {} );
    }

    void SceneValidationIssuesSubsystem::collectIssues( vector<ValidationIssue>& outListIssue ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        outListIssue.clear();
        outListIssue.reserve( _issueCount );
        for ( const auto& entry : _mapIssueBySource )
        {
            outListIssue.insert( outListIssue.end(), entry.second.begin(), entry.second.end() );
        }
    }

    uint32 SceneValidationIssuesSubsystem::getIssueCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _issueCount;
    }
} // namespace sw
