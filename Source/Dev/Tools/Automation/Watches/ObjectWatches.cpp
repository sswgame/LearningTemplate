/**
 * @file ObjectWatches.cpp
 * @brief 활성 씬의 오브젝트를 이름(`target`)으로 읽는 자동화 감시 값입니다 — `Object.X` · `Object.Y` · `Object.Z` · `Object.Exists` · `Object.Property` · `Object.DistanceTo` · `Camera.FrameObject` · `Camera.DrawnAspect`.
 * @details 대상 고르기 규칙은 `AutomationTarget`(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h`)이 정한다.
 */
#include "pch.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 질의 감시 값의 대상 오브젝트 월드 위치입니다. 대상이 없으면 이유를 적고 false 입니다. */
        [[nodiscard]] bool tryGetTargetPosition( const AutomationWatchQuery& query, float3& outPosition, AutomationWatchValue& outValue )
        {
            const GameObject*     pTarget = query.findTargetObject();
            const SceneComponent* pScene  = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
            {
                outValue.setText( query.describeMissing( "transform" ) );
                return false;
            }
            outPosition = pScene->getWorldPosition();
            return true;
        }

        /** @brief 감시 값 `Object.X` · `Object.Y` · `Object.Z` 입니다(축 0 · 1 · 2). */
        template <uint32 kAxis>
        [[nodiscard]] bool tryGetObjectAxis( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            float3 position{};
            if ( tryGetTargetPosition( query, position, outValue ) == false )
                return false;
            outValue.setNumber( kAxis == 0 ? position._x : ( kAxis == 1 ? position._y : position._z ) );
            return true;
        }

        /** @brief 감시 값 `Object.Exists` 입니다. 활성 씬에 그 오브젝트가 있으면 1, 없으면 0 입니다. 고를 수 없는 대상(같은 이름 여럿, 틀린 번호 글)은 값이 없습니다. */
        [[nodiscard]] bool tryGetObjectExists( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            if ( query._pManager == nullptr )
                return false;
            if ( query.getTargetLookup() == AutomationTargetLookup::Rejected )
            {
                outValue.setText( query.getTargetProblem() );
                return false;
            }
            outValue.setNumber( query.getTargetLookup() == AutomationTargetLookup::Found );
            return true;
        }

        /** @brief 카탈로그 키 형식 이름입니다. 감시 값을 읽을 때마다 intern 표를 찾지 않도록 한 번만 intern 합니다. */
        [[nodiscard]] const hashed_string& getCatalogKeyTypeName()
        {
            static const hashed_string s_name{ CatalogKeyBase::kTypeName };
            return s_name;
        }

        /** @brief 에셋 참조(`AssetRef<T>`) 형식 이름입니다. */
        [[nodiscard]] const hashed_string& getAssetRefTypeName()
        {
            static const hashed_string s_name{ AssetRefBase::kTypeName };
            return s_name;
        }

        /**
         * @brief 감시 값 `Object.Property` 입니다. 대상 오브젝트의 컴포넌트 PROPERTY 값(`key="<컴포넌트 타입>.<프로퍼티>"`)입니다.
         * @details 수(float32 · int32 · uint32)와 글(string), 열거(열거자 이름)를 읽는다. 선택과 무관하게 이름으로 고르므로 여러 오브젝트를 한 프레임에 비교할 수 있다
         *          (프리팹 인스턴스마다의 값, 플레이 전후의 값). 카탈로그 키(`CatalogKey`)는 항목 id 글로, `AssetRef` 는 경로 글로 읽는다. bool · 비트필드 깃발은 0/1 이다(`PropertyInfo::readObjectNumber`).
         */
        [[nodiscard]] bool tryGetObjectProperty( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const GameObject* pTarget = query.findTargetObject( outValue );
            if ( pTarget == nullptr )
                return false;
            string_view componentText;
            string_view propertyText;
            if ( StringUtil::trySplitOnce( query._key, '.', componentText, propertyText ) == false )
            {
                outValue.setText( "key must be <ComponentType>.<property>" );
                return false;
            }
            const string componentName( componentText );
            const string propertyName( propertyText );
            Component*   pComponent = pTarget->findComponentByTypeName( hashed_string( componentName ) );
            if ( pComponent == nullptr || pComponent->getTypeInfo() == nullptr )
            {
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "no %# on the target", componentName );
                outValue.setText( text );
                return false;
            }
            const PropertyInfo* pProperty = pComponent->getTypeInfo()->findProperty( hashed_string( propertyName ) );
            if ( pProperty == nullptr )
            {
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "no property %#", propertyName );
                outValue.setText( text );
                return false;
            }
            // 갈래는 내장 타입 표 한 곳(`reflect` 이름공간)이 정한다 — 숫자 · bool 은 수, 글 갈래는 글로 읽는다.
            // Other 가 아닌 갈래는 내장 타입에서만 나오므로 아래 갈래 안에서는 자리가 있다.
            const ReflectValueTypeInfo facts        = pProperty->resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
            const ReflectBuiltinIndex  builtinIndex = facts._builtinIndex;
            const ReflectBuiltinType   builtinClass = ReflectBuiltinInfo::getBuiltinType( builtinIndex );
            const void* const          pValue       = pProperty->getRawPointer( static_cast<const void*>( pComponent ) );
            float64                    number{ 0.0 };
            // 수 · bool · 비트필드 깃발은 칸 주인 형식이 읽는다. 비트필드는 pValue 가 nullptr 라 아래 글 갈래로 새지 않는다.
            if ( pProperty->readObjectNumber( builtinIndex, static_cast<const void*>( pComponent ), number ) )
            {
                outValue.setNumber( number );
            }
            else if ( builtinClass == ReflectBuiltinType::Text && pValue != nullptr )
            {
                outValue.setText( ReflectBuiltinInfo::formatBuiltin( builtinIndex, pValue ) );
            }
            else if ( pProperty->_typeName == getCatalogKeyTypeName() && pValue != nullptr )
            {
                outValue.setText( static_cast<const CatalogKeyBase*>( pValue )->toText() ); // 카탈로그 키는 항목 id 글이다(인스펙터 · XML 과 같은 글)
            }
            else if ( pProperty->_typeName == getAssetRefTypeName() && pValue != nullptr )
            {
                outValue.setText( static_cast<const AssetRefBase*>( pValue )->path() ); // 에셋 참조는 지금 경로다. `isAsset` 으로 견준다
            }
            else if ( facts._pEnum != nullptr && pValue != nullptr )
            {
                outValue.setText( facts._pEnum->getFlagsStringByValue( facts._pEnum->readValueFromMemory( pValue ) ) ); // 열거는 열거자 이름 글이다(XML 과 같은 글)
            }
            else
            {
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "property type %# is not readable here", pProperty->_typeName.c_str() );
                outValue.setText( text );
                return false;
            }
            return true;
        }

        /** @brief 감시 값 `Object.DistanceTo` 입니다. 대상과 `key` 이름의 오브젝트 사이 월드 거리(m)입니다. */
        [[nodiscard]] bool tryGetObjectDistanceTo( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            float3 position{};
            if ( tryGetTargetPosition( query, position, outValue ) == false )
                return false;
            const AutomationWatchQuery otherQuery = AutomationWatchQuery::make( query._pManager, query._key, string_view{} );
            float3                     otherPosition{};
            if ( tryGetTargetPosition( otherQuery, otherPosition, outValue ) == false )
                return false;
            outValue.setNumber( float3::getDistance( position, otherPosition ) );
            return true;
        }

        /** @brief 감시 값 `Camera.FrameObject` 입니다. 이번 프레임에 화면을 그리는 게임 카메라의 오브젝트 이름입니다(시퀀서 컷이 덮으면 컷 카메라). 카메라가 없으면 값이 없습니다. */
        [[nodiscard]] bool tryGetFrameCameraObject( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const CameraComponent* pCamera = query._pManager != nullptr ? query._pManager->getViews().findPrimaryCamera() : nullptr;
            const GameObject*      pOwner  = pCamera != nullptr ? &pCamera->getOwner() : nullptr;
            if ( pOwner == nullptr )
            {
                outValue.setText( "no game camera this frame" );
                return false;
            }
            outValue.setText( pOwner->getName().c_str() );
            return true;
        }
        /**
         * @brief 감시 값 `Camera.DrawnAspect` 입니다. 대상 오브젝트의 카메라가 마지막으로 그린 뷰의 가로세로 비입니다(0 = 그린 적 없음).
         * @details 패킷 짓기가 호스트 프레임마다 한 번 적어 `HostFrame` 이다 — 반사 감시 값(`FUNCTION( Watch )`)은 읽는 원천이 `Simulation` 하나라 여기서 등록한다.
         */
        [[nodiscard]] bool tryGetDrawnAspect( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const GameObject* pTarget = query.findTargetObject( outValue );
            if ( pTarget == nullptr )
                return false;
            const CameraComponent* pCamera = pTarget->getComponent<CameraComponent>();
            if ( pCamera == nullptr )
            {
                outValue.setText( "target object has no camera" );
                return false;
            }
            outValue.setNumber( pCamera->getDrawnAspect() );
            return true;
        }

        /** @brief 감시 값 `Camera.FrameViewCount` 입니다. 이번 프레임의 화면 뷰 수(주 화면 + 화면 사각형 카메라)입니다. */
        [[nodiscard]] bool tryGetFrameViewCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            if ( query._pManager == nullptr )
            {
                outValue.setText( "no active scene" );
                return false;
            }
            outValue.setNumber( static_cast<float64>( query._pManager->getViews().getCount() ) );
            return true;
        }
        /** @brief 감시 값 `Camera.PendingViewObject` 입니다. 뷰 목록의 곧 볼 카메라(컷 프리롤 — 스트리밍 원점에 더해진다) 오브젝트 이름이고, 없으면 `none` 입니다. */
        [[nodiscard]] bool tryGetPendingViewObject( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            if ( query._pManager == nullptr )
            {
                outValue.setText( "no active scene" );
                return false;
            }
            const CameraComponent* pCamera = query._pManager->getViews().findPendingCamera();
            outValue.setText( pCamera != nullptr ? pCamera->getOwner().getName().c_str() : "none" );
            return true;
        }
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( objectX, "Object.X", "World X of the target object (m)", &tryGetObjectAxis<0>, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( objectY, "Object.Y", "World Y of the target object (m)", &tryGetObjectAxis<1>, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( objectZ, "Object.Z", "World Z of the target object (m)", &tryGetObjectAxis<2>, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( objectExists, "Object.Exists", "1 when the active scene has an object named target", &tryGetObjectExists, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( objectProperty, "Object.Property", "Component property of the target object (key = <ComponentType>.<property>; numbers, strings and enum names)",
                               &tryGetObjectProperty, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( objectDistanceTo, "Object.DistanceTo", "World distance from the target object to the object named key (m)", &tryGetObjectDistanceTo, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraFrameObject, "Camera.FrameObject", "Name of the object whose camera draws this frame (a sequencer cut camera while one covers the frame)", &tryGetFrameCameraObject, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDrawnAspect, "Camera.DrawnAspect", "Width over height of the view the target object's camera drew last (0 = never drawn)", &tryGetDrawnAspect, true, false, HostFrame );
    SW_AUTOMATION_QUERY_WATCH( cameraFrameViewCount, "Camera.FrameViewCount", "Screen views this frame (the game camera plus screen-rect cameras; streaming loads around each)", &tryGetFrameViewCount, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraPendingViewObject, "Camera.PendingViewObject", "Name of the object whose camera the view list holds for the next cut; none without one", &tryGetPendingViewObject, false, false, Simulation );
} // namespace sw
