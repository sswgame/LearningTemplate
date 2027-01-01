#include "pch.h"

#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Config/EngineDefaultSettings.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/MissingComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "ClientOnlyTypeNames.gen.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <type_traits>
#include <utility>

namespace sw
{
    namespace
    {
        /*
         * 전용 서버가 짓지 않는 소스(런타임 UI · `Client/`)의 리플렉션 형식 이름 표입니다 — 서버가 씬에서 그 컴포넌트를 만나면 `MissingComponent` 가 아니라 조용히 건너뜁니다.
         * 표는 빌드(`Source/Engine/CMakeLists.txt`)가 클라이언트 전용 헤더에서 C++ 헤더로 만들어(`Scripts/generators/build_steps.py`) Engine 이미지에 굽는다(날 파일이 없어 이미지와 어긋나지 않는다). 서버는 그 형식을 모르므로
         *          이름 바꾸기 · 빠진 모듈(오류, 경고를 남기고 원문을 지킨다)과 클라이언트 전용(정상, 서버에는 할 일이 없다)을 이 표로 가른다.
         *          언리얼은 클래스를 서버도 지어 두고 HUD 를 띄우지 않지만, 여기는 클래스를 짓지 않으니 이름만 싣는다(기억). 클라이언트로 선 프로세스는 표를 읽지 않는다.
         */
        /** @struct ClientOnlyTypeTable @brief 표 읽기입니다. 전용 서버로 선 프로세스의 기동이 한 번 이미지의 표로 집합을 만들어 둡니다(`EngineStartupSettings`). */
        struct ClientOnlyTypeTable
        {
            /** @brief @p typeName 이 이 구성이 짓지 않는 클라이언트 전용 형식이면 true 입니다. 클라이언트로 선 프로세스(배포 클라이언트 · 에디터 · 게임)는 언제나 false 입니다. */
            [[nodiscard]] static bool isClientOnlyTypeSkipped( string_view typeName );
        };

        struct ObjectStateSerializerInternal
        {
            /**
             * @brief 이 오브젝트의 씬 컴포넌트에 붙어 있던 다른 오브젝트의 자식 하나입니다. 제자리에서 다시 읽는 동안 분리되었다가 다시 붙습니다.
             * @details 부모는 핸들이 아니라 안정 키(`타입#n`)로 기록한다. 식별 목록 없이 다시 읽으면 컴포넌트 id 가 바뀌고, 이름 기반
             *          부착 필드는 이름을 되돌리는 되돌리기에서 틀린다. 자식은 핸들로 기록한다(그쪽 오브젝트는 그대로 살아 있다).
             */
            struct ChildLink
            {
                TComponentHandle<SceneComponent> _child;
                string                           _parentKey;
                float3                           _localPosition; ///< 붙어 있던 동안의 로컬 — 부모 컴포넌트를 지울 때 자식은 월드를 지키며 떨어져 로컬이 바뀐다
                float3                           _localRotation;
                float3                           _localScale;
            };

            /**
             * @brief 상태 글에서 빠졌거나 빈 필수 칸(`PROPERTY( Required )`)과 겹친 열쇠의 경로를 모읍니다. 읽지 못하는 글은 빈 목록이다(역직렬화가 알린다).
             * @details 컴포넌트 목록 원소는 런타임 타입의 칸으로 본다(`XMLSerializer` · `JSONSerializer::collectSourceErrors`).
             *          형식은 문서를 여는 법만 가른다 — 빠짐 · 빈 이름 판정은 `PropertyConstraints::isRequiredValueMissing` 하나다.
             */
            template <typename TSerializer>
            static SourceContractErrors collectSourceErrors( const TypeInfo& typeInfo, string_view stateText, string& outObjectName )
            {
                SourceContractErrors sourceErrors;
                if constexpr ( std::is_same_v<TSerializer, JSONSerializer> )
                {
                    JSONDocument document;
                    if ( document.tryParse( stateText ) == false || document.getRoot().isObject() == false )
                        return sourceErrors;
                    const JSONValue root = document.getRoot();
                    JSONSerializer::collectSourceErrors( root, typeInfo, sourceErrors );
                    const JSONValue name = root.get( GameObject::kNameKey );
                    outObjectName        = name.isValid() && name.isString() ? name.asString() : string{};
                }
                else
                {
                    XMLDocument document;
                    if ( document.parse( stateText ) == false )
                        return sourceErrors;
                    const XMLNode root = document.getRoot();
                    XMLSerializer::collectSourceErrors( root, typeInfo, sourceErrors );
                    const utf8* const pName = root.findAttribute( GameObject::kNameKey );
                    outObjectName           = pName != nullptr ? string( pName ) : string{};
                }
                return sourceErrors;
            }

            /**
             * @brief 합친 상태 글(프리팹 기반 + override · 변형)에서 빠졌거나 빈 필수 칸과 겹친 열쇠를 오류로 알립니다. 하나라도 있으면 false 입니다.
             * @details 씬 · 프리팹 · 되돌리기의 텍스트 로드(XML · JSON)가 모두 이 자리를 지난다. override 는 일부 칸만 적으므로 원소마다 보지 않고 합친 뒤에 본다.
             */
            template <typename TSerializer>
            static bool reportSourceErrorsOnLoad( const TypeInfo& typeInfo, string_view stateText )
            {
                string               objectName;
                SourceContractErrors sourceErrors = collectSourceErrors<TSerializer>( typeInfo, stateText, objectName );
                // 모르는 칸 · 읽지 못한 값은 상태 읽기가 따로 다룬다 — 여기서는 원문 오류(필수 칸 · 겹친 열쇠)만 엄격한 읽기와 같은 로그로 알린다.
                return StrictReadResult( typeInfo, SerializeReadResult::Read, {}, std::move( sourceErrors ) ).report( objectName.empty() ? string_view( "(unnamed)" ) : string_view( objectName ) );
            }

            /**
             * @brief 에셋에서 읽은 컴포넌트마다 선언된 범위(`Min` · `Max`)와 읽기 검사(`REFLECT( ReadValidate )`)를 봅니다.
             * @details XML 읽기의 검사는 루트에서 돌아 소유 포인터 너머의 컴포넌트를 보지 않는다(JSON · 바이너리는 객체를 읽을 때마다 본다).
             *          복원(`restore`)은 덜 채운 컴포넌트를 받아야 해 에셋 읽기만 부른다.
             */
            [[nodiscard]] static bool areComponentsAccepted( const GameObject& gameObject )
            {
                bool bAccepted = true;
                gameObject.forEachComponent( [&bAccepted]( const Component* pComp )
                {
                    const TypeInfo* pTypeInfo = pComp->getTypeInfo();
                    if ( pTypeInfo != nullptr && PropertyConstraints::isReadAccepted( *pTypeInfo, ObjectAddress{ pComp }, {} ) == false )
                        bAccepted = false;
                } );
                return bAccepted;
            }

            /**
             * @brief 파일에서 온 상태를 읽지 못했으면 그 파일을 알립니다. 앞의 오류들은 오브젝트 · 컴포넌트만 적는다 — 까닭이 무엇이든 여기 한 곳이 파일을 적는다.
             * @return @p bLoaded 그대로
             */
            [[nodiscard]] static bool reportSourceOnFailure( const bool bLoaded, const GameObject& gameObject, const ObjectLoadContext& context )
            {
                if ( bLoaded == false && context._sourceName.empty() == false )
                    SW_LOG_ERROR_ID( "ObjectStateSerializer.StateSourceNotRead", "'%#' 에 적힌 오브젝트 '%#' 의 상태를 읽지 못했다", context._sourceName, gameObject.getName().c_str() );
                return bLoaded;
            }

            /** @brief 로드를 멈추지 않는 로그에 적을 출처 글입니다. 파일에서 오지 않은 상태(되돌리기 · 복제 · 세이브)는 "memory" 입니다. */
            static string_view getSourceLabel( string_view sourceName ) { return sourceName.empty() ? string_view{ "memory" } : sourceName; }

            /**
             * @brief 저장 직전에 SceneComponent 의 부착 필드를 `_pParent` 에서 채웁니다.
             * @details 읽은 부착 필드로 계층을 연결하는 곳은 `ObjectStateBatch::finish` 하나다.
             */
            static void syncAttachProperties( const GameObject& object, const ObjectSaveParams& params )
            {
                for ( Component* pComp : object.getComponents() )
                {
                    const SceneComponent* pSceneComp = TypeCastUtil::castTo<SceneComponent>( pComp );
                    if ( pSceneComp != nullptr )
                        pSceneComp->syncAttachSerializeProperties( params );
                }
            }

            /**
             * @brief 다시 읽기 전에 다른 오브젝트의 자식 연결을 기록합니다.
             * @details 제자리에서 다시 읽으면(되돌리기, 다시 하기, 프리팹으로 되돌리기, 플레이 종료 복원) 컴포넌트를 모두 지우고 새로
             *          만드는데, 씬 컴포넌트의 소멸자가 자식을 분리해서 다른 오브젝트의 자식들이 루트가 된다. 로드는 이 오브젝트 안의
             *          부착만 다시 붙이므로, 이 기록이 없으면 부모 속성 하나를 고치고 되돌릴 때 자식이 떨어진다.
             */
            static void captureChildLinks( const GameObject* pGameObject, vector<ChildLink>& outListLink )
            {
                outListLink.clear();
                for ( Component* pComp : pGameObject->getComponents() )
                {
                    SceneComponent* pScene = ( pComp != nullptr && pComp->isPendingDestroy() == false ) ? TypeCastUtil::castTo<SceneComponent>( pComp ) : nullptr;
                    if ( pScene == nullptr )
                        continue;
                    for ( SceneComponent* pChild : pScene->getChildren() )
                    {
                        const bool bForeignChild = pChild == nullptr || &pChild->getOwner() == pGameObject;
                        if ( bForeignChild )
                            continue;
                        outListLink.push_back( ChildLink{ TComponentHandle<SceneComponent>{ pChild }, ComponentStableKey::makeKey( pScene ), pChild->getLocalPosition(),
                                                          pChild->getLocalRotation(), pChild->getLocalScale() } );
                    }
                }
            }

            /**
             * @brief 기록해 둔 자식을 새로 만든 같은 위치의 부모(안정 키)에 다시 붙입니다. 그 위치가 없으면 primary 에, 그것도 없으면 루트로 둡니다.
             * @details 자식의 로컬 트랜스폼은 그대로라 부모가 같은 값으로 돌아오면 월드도 그대로다. 붙이는 함수가 계층 활성도 맞춘다.
             */
            static void restoreChildLinks( GameObject* pGameObject, const vector<ChildLink>& listLink )
            {
                GameObjectManager* pManager = pGameObject->getMutableManager();
                if ( pManager == nullptr )
                    return;
                for ( const ChildLink& link : listLink )
                {
                    SceneComponent* pChild = pManager->resolveComponent( link._child );
                    if ( pChild == nullptr )
                        continue;
                    SceneComponent* pParent = TypeCastUtil::castTo<SceneComponent>( ComponentStableKey::findComponent( pGameObject, link._parentKey ) );
                    if ( pParent == nullptr )
                        pParent = pGameObject->getPrimarySceneComponent();
                    if ( pParent == nullptr )
                    {
                        SW_LOG_WARNING_ID( "ObjectStateSerializer.PlaceLoadLeftChild", "In-place load of '%#' left child '%#' as a root (no scene component to attach to)",
                                           pGameObject->getName().c_str(), pChild->getOwnerName().c_str() );
                        continue;
                    }
                    if ( pChild->getParent() != pParent && pChild->attachToComponent( pParent ) == false )
                    {
                        SW_LOG_WARNING_ID( "ObjectStateSerializer.PlaceLoadCouldNot", "In-place load of '%#' could not re-attach child '%#'", pGameObject->getName().c_str(),
                                           pChild->getOwnerName().c_str() );
                        continue;
                    }
                    // 부모 컴포넌트를 지울 때(`clearComponents`) 자식은 월드를 지키며 떨어져 로컬이 바뀌었다 — 붙어 있던 로컬로 되돌린다. 그래야 부모가 다른 자리로 돌아와도
                    // 자식이 부모를 따라간다(에디터 되돌리기가 부모 스냅샷을 다시 읽는다 — 부모를 옮긴 뒤 되돌리면 자식이 옮긴 만큼 어긋났다).
                    pChild->setLocalPosition( link._localPosition );
                    pChild->setLocalRotation( link._localRotation );
                    pChild->setLocalScale( link._localScale );
                }
            }

            /**
             * @brief 상태를 읽은 오브젝트를 주변 상태에 다시 맞춥니다. 이름이 바뀌었으면 매니저의 이름 테이블을, 그리고 활성 계층을 맞춥니다.
             * @details XML, JSON, 바이너리 세 로더가 함께 쓴다. 한 포맷만 빠뜨리면 그 포맷으로 되돌린 오브젝트만
             *          이름으로 찾을 수 없게 된다. 부모 연결, 핸들, 컴포넌트 알림(`onPostLoad`)은 여기서 하지 않는다. 배치
             *          (`ObjectStateBatch::finish`)가 모두 읽은 뒤에 처리한다.
             */
            static void finishLoad( GameObject* pGameObject, const hashed_string& oldName )
            {
                if ( pGameObject->getName() != oldName && pGameObject->getManager() != nullptr )
                    pGameObject->getMutableManager()->notifyNameChanged( pGameObject, oldName, pGameObject->getName() );

                pGameObject->setActive( pGameObject->isActiveSelf() );
            }

            /** @brief 상태가 이 오브젝트를 가리킬 때 쓰는 id 입니다. 컨텍스트가 따로 주지 않았으면 복원하는 원래 id 입니다. */
            static uint64 resolveSavedID( const ObjectLoadContext& context )
            {
                if ( context._savedID != 0 )
                    return context._savedID;
                return ( context._pIdentity != nullptr ) ? context._pIdentity->_objectID : 0;
            }

            /**
             * @brief 이름으로 컴포넌트를 만들어 소유자에 붙입니다(역직렬화 팩토리).
             * @details 모르는 타입(게임 모듈이 로드되지 않았거나, 이름을 바꿨는데 별칭이 없는 경우)은 만들지 못한다. 어느 오브젝트의 어느 타입인지 경고하고,
             *          원문은 `keepMissingComponent` 가 맡는다.
             */
            static void* createOwnedComponent( void* pOuter, const hashed_string& typeName )
            {
                GameObject* pGameObject = static_cast<GameObject*>( pOuter );
                if ( pGameObject == nullptr || pGameObject->getManager() == nullptr )
                    return nullptr;
                // 만들지 못하면 직렬화기가 원문을 `keepMissingComponent` 에 맡긴다(경고도 그쪽이 한다).
                return pGameObject->getMutableManager()->addComponentByName( pGameObject, typeName, false );
            }

            /**
             * @brief 모르는 타입의 컴포넌트 원문을 `MissingComponent` 에 보관합니다. 건너뛰면 그대로 저장할 때 그 값이 영영 사라집니다.
             * @param sourceName 상태가 온 파일(`ObjectLoadContext::_sourceName`)입니다. 이 오류는 로드를 멈추지 않아 `reportSourceOnFailure` 를 지나지 않는다 — 여기서 적는다.
             */
            static bool keepMissingComponent( void* pOuter, const SerializeContext::OpaqueElementView& element, string_view sourceName )
            {
                GameObject* pGameObject = static_cast<GameObject*>( pOuter );
                if ( pGameObject == nullptr )
                    return false;
                // 전용 서버가 짓지 않는 클라이언트 전용 형식(HUD · 마커 · 월드 위젯)은 서버에 할 일이 없다 — 만들지 않고 조용히 건너뛴다(서버는 씬을 다시 저장하지 않는다).
                if ( ClientOnlyTypeTable::isClientOnlyTypeSkipped( element._typeName ) )
                    return true;
                MissingComponent* pMissing = pGameObject->addComponent<MissingComponent>();
                if ( pMissing == nullptr )
                    return false;
                pMissing->setOriginalElement( element );
                // 아는 타입인데 이름으로 만들지 못한다 — 데이터로 놓을 수 없는 컴포넌트(`REFLECT( NotPlaceable )` · 추상)다. 데이터가 틀렸으니 오류다(원문은 남겨 저장이 지우지 않는다).
                const TypeInfo* pKnownType = engine::EngineScopeUtil::isEveryEngineSubsystemBound() ? engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( hashed_string( element._typeName ) ) : nullptr;
                if ( pKnownType != nullptr )
                {
                    SW_LOG_ERROR_ID( "ObjectStateSerializer.ComponentNotPlaceable", "'%#' has a component '%#' that data cannot place (not placeable or abstract - code spawns it) - not created, kept as MissingComponent (source: %#)",
                                     pGameObject->getName().c_str(), element._typeName, getSourceLabel( sourceName ) );
                    return true;
                }
                SW_LOG_WARNING_ID( "ObjectStateSerializer.ComponentUnknownTypeKept", "'%#' has a component of unknown type '%#' - kept as MissingComponent, saving writes its data back unchanged (source: %#)",
                                   pGameObject->getName().c_str(), element._typeName, getSourceLabel( sourceName ) );
                return true;
            }

            /** @brief 원소가 `MissingComponent` 이면 보관한 원문을 반환합니다. 직렬화기가 같은 형식이면 그대로 다시 씁니다. */
            static bool tryGetMissingComponentElement( const void* pElement, SerializeContext::OpaqueElementView& outElement )
            {
                const Component* pComp                = static_cast<const Component*>( pElement );
                const bool       bNotMissingComponent = pComp == nullptr || pComp->isPendingDestroy() || pComp->getTypeInfo() != MissingComponent::StaticType();
                if ( bNotMissingComponent )
                    return false;
                return static_cast<const MissingComponent*>( pComp )->tryGetOriginalElement( outElement );
            }

            /** @brief 저장할 컴포넌트의 타입입니다. 곧 사라질 것과 파생 컴포넌트(`Component::isTransient`)는 없음이다 — 세 형식의 쓰기가 모두 이것으로 건너뛴다. */
            static const TypeInfo* findSavedTypeInfo( const void* pInstance )
            {
                const Component* pComp = static_cast<const Component*>( pInstance );
                if ( pComp == nullptr || pComp->isPartOfSavedState() == false )
                    return nullptr;
                return pComp->getTypeInfo();
            }

            /** @brief 프로세스 토큰을 새로 정합니다(운영체제 난수 64 비트). 0 은 "토큰 없음"과 구분되지 않아 피합니다. */
            static uint64 makeProcessToken()
            {
                const uint64 token = SecureRandom::nextUint64();
                return ( token != 0 ) ? token : 1;
            }

            /**
             * @brief 오브젝트 상태를 읽고 쓰는 문맥입니다. 컴포넌트 핸들 처리기(텍스트 · 바이너리)는 여기서 한 번만 등록합니다.
             * @details 읽기는 두 형태(런타임 id · 키)를 읽는 처리기이고, 쓰기는 @p componentTextWriter · @p componentBinaryWriter 입니다. 읽기 경로는 런타임 글
             *          (`ReferenceWriter::writeRuntimeComponentText`)과 빈 바이너리 쓰기를, 쓰기 경로는 `GameObjectWriteContext` 가 저장 형태를 고르는 쓰기를 넘깁니다.
             * @param pOutMapKeyText 읽은 키 글을 해시와 함께 모을 표입니다(`readComponentHandleText` · `readComponentHandleBinary`). 쓰기 경로는 읽지 않으므로 nullptr 입니다.
             * @param sourceName 읽는 상태가 온 파일입니다(`keepMissingComponent`). 문맥보다 오래 살아야 합니다.
             */
            static SerializeContext makeGameObjectContext( GameObject* pGameObject, SerializePurpose purpose, const SerializeContext::TextWriteFunction& componentTextWriter,
                                                           const SerializeContext::BinaryWriteFunction& componentBinaryWriter, ObjectStateBatch::ComponentKeyTextMap* pOutMapKeyText, string_view sourceName )
            {
                SerializeContext serializeContext = SerializeContext::deriveFromDefault( purpose );
                serializeContext.setOuterInstance( pGameObject );
                serializeContext.setOwnedPointerFactory( &createOwnedComponent );
                serializeContext.setRuntimeTypeInfoFn( &findSavedTypeInfo );
                serializeContext.setOpaqueElementHandlers( SW_DELEGATE_LAMBDA( SerializeContext::OpaqueElementKeepFunction, [sourceName]( void* pOuter, const SerializeContext::OpaqueElementView& element )
                { return keepMissingComponent( pOuter, element, sourceName ); } ),
                                                           &tryGetMissingComponentElement );
                // 현재 타입에 없는 필드는 건너뛰고 읽는다. 세 형식이 같은 규칙이다. 바이너리가 실패하면 컴포넌트 PROPERTY 하나를 지웠을 때 그
                // 컴포넌트를 가진 모든 오브젝트의 세이브와 플레이 스냅샷(핫 리로드 뒤 Stop)을 읽지 못한다. 오브젝트 자기 필드도 같다. 바이너리의
                // 버전 붙은 읽기가 이 값을 같은 버전의 orphan 정책으로 읽는다(`SchemaOrphanPolicy::Ignore`). 버전이 다른 상태는 그래도 거절한다.
                // 버린 필드는 세 형식이 같이 지나는 `SchemaReadUtil::finishVersionedRead` 이 이름과 함께 로드마다 한 번 알린다. 텍스트 저작 로드(`load`)는 엄격 읽기라 모르는 칸이면 거절한다.
                serializeContext.setAllowUnknownProperties( true );
                // 컴포넌트 핸들은 두 형태를 읽는다(런타임 id, 파일 형태의 키). 쓰기를 비우면 값 형식의 함수 표(`ReflectValueOps`)가 쓴다.
                serializeContext.registerTextHandler( getComponentHandleTypeName(), componentTextWriter,
                                                      SW_DELEGATE_LAMBDA( SerializeContext::TextReadFunction, [pOutMapKeyText]( void* pPointer, string_view text )
                { return readComponentHandleText( pPointer, text, pOutMapKeyText ); } ) );
                serializeContext.registerBinaryHandler( getComponentHandleTypeName(), componentBinaryWriter,
                                                        SW_DELEGATE_LAMBDA( SerializeContext::BinaryReadFunction, [pOutMapKeyText]( void* pPointer, const uint8* pData, size_t size, size_t& offset )
                { return readComponentHandleBinary( pPointer, pData, size, offset, pOutMapKeyText ); } ) );
                return serializeContext;
            }

            /** @brief `GameObjectHandle` 의 타입 이름입니다. 리플렉션 PROPERTY 의 타입 이름과 텍스트 핸들러 이름이 같습니다. */
            static const hashed_string& getObjectHandleTypeName()
            {
                static const hashed_string s_typeName{ "GameObjectHandle" };
                return s_typeName;
            }

            /**
             * @brief @p pObject 의 컴포넌트 가운데 안정 키(지역 id 키 `#<16진>`)의 해시가 @p keyHash 인 것입니다. 없으면 nullptr 입니다(옛 키 `이름#n` 의 해시는 맞지 않는다).
             */
            static Component* findComponentByKeyHash( GameObject* pObject, uint64 keyHash )
            {
                Component* pFound = nullptr;
                pObject->forEachComponent( [&]( Component* pComp )
                {
                    if ( pFound != nullptr || pComp == nullptr )
                        return;
                    if ( hashComponentKey( ComponentStableKey::makeKey( pComp ) ) == keyHash )
                        pFound = pComp;
                } );
                return pFound;
            }

            /** @brief `ComponentHandle` 의 타입 이름입니다. 타입 핸들(`TComponentHandle<T>`)도 파서가 이 이름으로 기록합니다(`PropertyInfo::_handleTargetTypeName` 에 대상 `T`). */
            static const hashed_string& getComponentHandleTypeName()
            {
                static const hashed_string s_typeName{ "ComponentHandle" };
                return s_typeName;
            }

            /**
             * @brief 오브젝트의 컴포넌트 속성마다 @p visitor 를 돌려, 옮기지 못한 속성이 있으면 false 를 반환합니다.
             * @details 같은 실행의 상태(`Live`)면 런타임 id 그대로가 맞다. 파일 id 는 이 실행에서 다른 오브젝트일 수 있으므로 옮기지 못한 것은 로드 오류다.
             *          비우지 않는다 — 값이 조용히 사라지는 폴백이다.
             */
            template <typename TRemapVisitor>
            static bool visitAllProperties( const TypeRegistry& registry, TRemapVisitor& remapVisitor, GameObject* pObject, ObjectIDSpace idSpace, const utf8* pLeafType )
            {
                // 칸 차례(기반부터)와 구조체 값 · 컨테이너 안으로 내려가기는 걷기 한 곳(`ReflectPropertyVisitor`)이 정하고, 잎(핸들)을 바꾸는 일은 방문자가 맡는다.
                const ReflectPropertyVisitor propertyVisitor{ registry, TRemapVisitor::makeVisitParams() };
                bool                         bAllVisited = true;
                for ( Component* pComp : pObject->getComponents() )
                {
                    const TypeInfo* pTypeInfo = ( pComp != nullptr && pComp->isPendingDestroy() == false ) ? pComp->getTypeInfo() : nullptr;
                    if ( pTypeInfo == nullptr || remapVisitor.needsVisit( *pTypeInfo ) == false )
                        continue;
                    const PropertyInfo* pTopProperty = nullptr;
                    bool                bTopReported = false;
                    (void)propertyVisitor.visitProperties( *pTypeInfo, static_cast<void*>( pComp ), [&]( const ReflectVisitField& field )
                    {
                        if ( field._depth == 0 )
                        {
                            pTopProperty = &field._property;
                            bTopReported = false;
                        }
                        const ReflectVisitFlow flow = remapVisitor( field );
                        // 고칠 수 없는 잎은 그것을 품은 최상위 칸의 이름으로 한 번 알린다.
                        const bool bRemapFailed = remapVisitor.takeRemapFailed();
                        const bool bReportsNow  = idSpace == ObjectIDSpace::Saved && bTopReported == false;
                        if ( bRemapFailed && bReportsNow )
                        {
                            SW_LOG_ERROR_ID( "Object.PropertyCannotRemap", "Property '%#::%#' of '%#' holds %# a load batch cannot remap (inside a set element or a map key that is a struct or "
                                                                           "container, or a copy failed) - the load fails",
                                             pTypeInfo->_fullyQualifiedName.c_str(), pTopProperty->_name.c_str(), pObject->getName().c_str(), pLeafType );
                            bAllVisited  = false;
                            bTopReported = true;
                        }
                        return flow;
                    } );
                }
                return bAllVisited;
            }

            /** @brief 파일 형태의 컴포넌트 자리(키 해시)에 세우는 표지 비트입니다. 런타임 컴포넌트 id 는 작은 카운터라 이 비트를 쓰지 않는다. */
            static constexpr uint64 kComponentKeyHashMarker = 1ull << 63;

            /**
             * @brief 파일에 적는 컴포넌트 키(`타입#n`)의 해시입니다. 읽은 핸들의 `componentID` 자리에 들어가고, 배치가 대상 오브젝트의 컴포넌트 키 해시와 맞춰 찾습니다.
             * @details 최상위 비트(`kComponentKeyHashMarker`)를 세운다. 그래야 읽는 쪽이 값만 보고 파일 형태와 런타임 id 를 가른다 — 같은 세이브를 같은 실행에서
             *          복원(`Live`)하든 다른 실행에서 읽든(`Saved`) 쓴 형태가 맞는다.
             */
            static uint64 hashComponentKey( string_view key ) { return Hash::compute( key.data(), key.size(), TextCase::Exact ) | kComponentKeyHashMarker; }

            /** @brief 읽은 컴포넌트 자리가 파일 형태(키 해시)인지 가립니다. */
            static bool isComponentKeyHash( uint64 componentID ) { return ( componentID & kComponentKeyHashMarker ) != 0; }

            /**
             * @brief 컴포넌트 핸들 텍스트(`오브젝트:컴포넌트`)를 읽습니다. 컴포넌트 자리가 숫자면 런타임 id 이고, 아니면 파일 형태의 키(`타입#n`)라서 해시로 둡니다.
             * @details 두 형태는 쓴 쪽이 정한다(`ReferenceWriter::writesFileForm`). 읽은 값은 배치가 끝날 때 이 실행의 컴포넌트로 바뀝니다(`ObjectStateBatch::finish`).
             *          키 글은 @p pOutMapKeyText 에 해시와 함께 남긴다. 핸들은 해시만 들어, 대상이 모르는 타입(`MissingComponent`)이라 풀지 못한 참조를
             *          다시 글로 저장하려면 원래 글이 있어야 한다(유니티 Missing Script 처럼 참조 글을 그대로 되쓴다).
             */
            [[nodiscard]] static bool readComponentHandleText( void* pPointer, string_view text, ObjectStateBatch::ComponentKeyTextMap* pOutMapKeyText )
            {
                const string_view trimmed = StringUtil::trim( text );
                const size_t      sep     = trimmed.find( ':' );
                if ( sep == string_view::npos )
                    return false;
                uint64 objectID{ 0 };
                if ( StringUtil::parseUint64( StringUtil::trim( trimmed.substr( 0, sep ) ), objectID, StringUtil::kDecimalBase ) == false )
                    return false;
                const string_view second = StringUtil::trim( trimmed.substr( sep + 1 ) );
                if ( second.empty() )
                    return false;
                uint64 componentID{ 0 };
                if ( StringUtil::parseUint64( second, componentID, StringUtil::kDecimalBase ) == false )
                {
                    componentID = hashComponentKey( second );
                    if ( pOutMapKeyText != nullptr && ContainerUtil::contains( *pOutMapKeyText, componentID ) == false )
                        pOutMapKeyText->emplace( componentID, string( second ) );
                }
                *static_cast<ComponentHandle*>( pPointer ) = ComponentHandle::makeOwned( objectID, componentID );
                return true;
            }

            /**
             * @brief 컴포넌트 핸들 바이너리(`ReferenceWriter::writeComponentBinary` 의 짝)를 읽습니다. 핸들 16 바이트이고, 컴포넌트 자리가 키 해시면 키의 지역 id 8 바이트가 뒤따릅니다.
             * @details 키 글은 @p pOutMapKeyText 에 남긴다(글 읽기와 같은 몫). 해시만 실으면 다른 실행에서 읽어 풀지 못한 참조를 글로 저장할 때 `#<16진>` 을 되살릴 길이 없다.
             */
            [[nodiscard]] static bool readComponentHandleBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset, ObjectStateBatch::ComponentKeyTextMap* pOutMapKeyText )
            {
                if ( offset > size )
                    return false;
                ByteReader            reader( pData + offset, size - offset );
                const ComponentHandle handle  = reader.readPod<ComponentHandle>();
                const uint64          localID = isComponentKeyHash( handle.getComponentID() ) ? reader.readPod<uint64>() : 0;
                if ( reader.hasFailed() )
                    return false;
                if ( localID != 0 )
                {
                    string key = ComponentStableKey::formatKey( localID );
                    if ( hashComponentKey( key ) != handle.getComponentID() )
                        return false; // 해시와 지역 id 가 다른 컴포넌트를 말한다 — 깨진 바이트다
                    if ( pOutMapKeyText != nullptr )
                        pOutMapKeyText->emplace( handle.getComponentID(), std::move( key ) );
                }
                *static_cast<ComponentHandle*>( pPointer ) = handle;
                offset += reader.getOffset();
                return true;
            }

            /**
             * @brief 저장할 때 `GameObjectHandle` 값을 저장할 id 로 바꿔 쓰는 텍스트와 바이너리 처리기입니다. 부착과 같은 규칙입니다(`ObjectSaveParams::getSavedObjectID`).
             * @details 세 형식이 모두 이 처리기를 거친다. 런타임 id 를 그대로 적으면 씬 파일을 다시 열 때 같은 값을 받은 다른 오브젝트를 가리킬 수 있다.
             *          핸들은 값 형식이라 처리기가 없으면 함수 표가 8 바이트를 그대로 쓴다. 텍스트 처리기만 두면 바이너리(쿠킹한 씬, 세이브)는 런타임
             *          id 를 그대로 싣고, 읽는 배치가 그 id 를 파일 id 로 찾지 못해 핸들이 비게 된다. 바이너리 처리기도 같은 8 바이트 형태로 바꿔 적는다.
             */
            struct ReferenceWriter
            {
                const ObjectSaveParams* _pParams{ nullptr };
                const GameObject*       _pOuter{ nullptr }; ///< 지금 쓰는 오브젝트다. 컴포넌트 핸들의 대상이 이 오브젝트의 것인지(소유자 0) 가린다

                /** @brief 컴포넌트 핸들의 런타임 id 글(`오브젝트:컴포넌트`)입니다. 같은 실행의 스냅샷이 쓰고, 읽기 처리기의 숫자 분기가 읽는다. */
                static string writeRuntimeComponentText( const void* pValue )
                {
                    return static_cast<const ComponentHandle*>( pValue )->toText();
                }

                /**
                 * @brief 컴포넌트 핸들을 파일 형태로 적는가입니다. 저장 id 표가 있거나(씬 파일), 프리팹(바깥 참조를 적지 않음)이거나, 세이브이면 그렇고,
                 *        아니면 런타임 id 를 그대로 적습니다(같은 실행의 스냅샷 · 되돌리기 · 복제).
                 * @details 파일 형태는 `{대상 오브젝트의 저장 id, 컴포넌트 안정 키}` 다. 파일 상태에는 컴포넌트 자신의 id 가 없고, 런타임 컴포넌트 id 는 읽는 실행에서
                 *          우연히 같은 값을 받은 다른 컴포넌트를 가리킨다. 부착(`SceneComponent::AttachReference`)과 같은 방식이다. 세이브는 다른 실행에서 읽을 수 있어 늘 파일 형태이고,
                 *          같은 실행에서 복원해도 읽는 쪽이 키 해시의 표지 비트로 형태를 알아본다(`isComponentKeyHash`).
                 */
                bool writesFileForm() const
                {
                    return _pParams->_pMapSavedID != nullptr || _pParams->_bOmitExternalParent || _pParams->getPurpose() == SerializePurpose::SaveGame;
                }

                /** @brief 파일 형태의 컴포넌트 참조 하나입니다. `_keyHash` 가 0 이면 "대상 없음" 입니다. */
                struct ComponentReference
                {
                    uint64 _objectID{ 0 }; ///< 0 이면 이 오브젝트 자신(부착의 "소유자 필드가 비면 자기 자신" 과 같은 규칙)
                    string _key{};         ///< 키 글이다. 풀지 못해 남긴 참조인데 글을 모르면(숫자 글로만 적힌 옛 파일) 비어 있다
                    uint64 _keyHash{ 0 };  ///< `hashComponentKey( _key )` 다. 바이너리가 이 값을 적는다
                };

                /**
                 * @brief @p pValue 의 컴포넌트 핸들이 가리키는 컴포넌트를 파일 형태로 바꿉니다.
                 * @details 대상이 없거나(사라졌거나 비었거나), 이 파일에 없는 다른 오브젝트의 컴포넌트면 "대상 없음" 입니다. 프리팹은 바깥 오브젝트를 적지 않습니다.
                 *          핸들이 키 해시를 그대로 들고 있으면 대상 오브젝트에 그 키의 컴포넌트가 없어 로드가 풀지 못하고 남긴 참조다(`ObjectStateBatch::resolveComponentReference`).
                 *          키 글은 글과 바이트가 모두 싣고 와 매니저가 기억한다(`GameObjectManager::rememberComponentKey`).
                 *          비우면 모듈이 안 뜨거나 대상의 지역 id 가 바뀐 채 저장할 때 참조가 사라진다.
                 */
                ComponentReference computeComponentReference( const void* pValue ) const
                {
                    ComponentReference       reference;
                    const ComponentHandle&   handle   = *static_cast<const ComponentHandle*>( pValue );
                    const GameObjectManager* pManager = _pOuter != nullptr ? _pOuter->getManager() : nullptr;
                    if ( pManager == nullptr || handle.isValid() == false )
                        return reference;

                    const GameObject* pTargetObject = nullptr;
                    if ( isComponentKeyHash( handle.getComponentID() ) )
                    {
                        pTargetObject = pManager->findGameObjectByID( handle.objectID() );
                        if ( pTargetObject == nullptr )
                            return reference;
                        reference._key     = string{ pManager->findComponentKey( handle.getComponentID() ) };
                        reference._keyHash = handle.getComponentID();
                    }
                    else
                    {
                        const Component* pTarget = pManager->resolveComponent( handle );
                        if ( pTarget == nullptr )
                            return reference;
                        reference._key = ComponentStableKey::makeKey( pTarget );
                        if ( reference._key.empty() )
                            return reference;
                        reference._keyHash = hashComponentKey( reference._key );
                        pTargetObject      = &pTarget->getOwner();
                    }

                    if ( pTargetObject != _pOuter )
                    {
                        reference._objectID = _pParams->_bOmitExternalParent ? 0 : _pParams->getSavedObjectID( handle.objectID() );
                        if ( reference._objectID == 0 )
                            reference = ComponentReference{};
                    }
                    return reference;
                }

                string writeComponent( const void* pValue ) const
                {
                    if ( writesFileForm() == false )
                        return writeRuntimeComponentText( pValue );
                    const ComponentReference reference = computeComponentReference( pValue );
                    if ( reference._keyHash == 0 )
                        return string{ "0:0" };
                    // 키 글을 모르는 남긴 참조(예전 저장이 해시를 숫자로 적은 파일)는 해시를 숫자로 적는다. 읽기가 표지 비트로 키 해시임을 알아봐 같은 값으로 돌아온다 — 값을 잃지 않는다.
                    StringBuilder<constant::buffer::kMax128> builder;
                    if ( reference._key.empty() )
                        builder.appendFormat( "%#:%#", reference._objectID, reference._keyHash );
                    else
                        builder.appendFormat( "%#:%#", reference._objectID, reference._key );
                    return builder.toString();
                }

                /**
                 * @brief 핸들 하나(16 바이트)를 쓰고, 컴포넌트 자리가 키 해시면 키의 지역 id(8 바이트, 모르면 0)를 이어 씁니다. 읽기는 `readComponentHandleBinary` 입니다.
                 * @details 런타임 형태로 쓰는 스냅샷도 풀지 못해 남긴 참조는 키 해시를 든다 — 표지 비트 하나로 갈리므로 같은 길이다.
                 */
                void writeComponentBinary( const void* pValue, vector<uint8>& outListBuffer ) const
                {
                    ComponentHandle written = *static_cast<const ComponentHandle*>( pValue );
                    string          key;
                    // 빈 핸들은 두 형태의 바이트가 같다(0 두 칸).
                    if ( _pParams->_pOutPurposeDependent != nullptr && written != ComponentHandle{} )
                        *_pParams->_pOutPurposeDependent = true;
                    if ( writesFileForm() )
                    {
                        ComponentReference reference = computeComponentReference( pValue );
                        written                      = reference._keyHash == 0 ? ComponentHandle{} : ComponentHandle::makeOwned( reference._objectID, reference._keyHash );
                        key                          = std::move( reference._key );
                    }
                    else if ( isComponentKeyHash( written.getComponentID() ) && _pOuter->getManager() != nullptr )
                    {
                        key = string{ _pOuter->getManager()->findComponentKey( written.getComponentID() ) };
                    }
                    ByteWriter writer{ outListBuffer };
                    writer.writePod( written );
                    if ( isComponentKeyHash( written.getComponentID() ) )
                        writer.writePod( ComponentStableKey::parseKey( key ).value_or( uint64{ 0 } ) );
                }

                uint64 computeSavedID( const void* pValue ) const
                {
                    const GameObjectHandle& handle = *static_cast<const GameObjectHandle*>( pValue );
                    const bool              bOmit  = handle.isValid() == false || _pParams->_bOmitExternalParent;
                    return bOmit ? 0 : _pParams->getSavedObjectID( handle.objectID() );
                }

                string write( const void* pValue ) const { return sw::to_string( computeSavedID( pValue ) ); }

                /** @brief 값 형식의 바이너리와 같은 형태(핸들 하나의 바이트)로 저장할 id 를 씁니다. 읽기는 값 형식의 함수 표가 합니다. */
                void writeBinary( const void* pValue, vector<uint8>& outListBuffer ) const
                {
                    ByteWriter{ outListBuffer }.writePod( GameObjectHandle::fromValue( computeSavedID( pValue ) ) );
                }
            };

            /**
             * @brief 오브젝트 상태를 쓰는 문맥입니다. 핸들 텍스트와 바이너리 처리기를 `_writer` 로 등록합니다.
             * @details 처리기가 `_writer` 를 가리키므로 둘을 한 값으로 묶고 복사 · 이동을 막는다. 그래서 문맥을 만들고 처리기 등록을 잊거나,
             *          쓰기 객체보다 문맥이 오래 사는 모양을 쓸 수 없다. 읽기는 값 형식의 함수 표가 하며, 옮기는 일은 배치가 모두 읽은 뒤 한다(`ObjectStateBatch::finish`).
             */
            class GameObjectWriteContext
            {
            public:
                GameObjectWriteContext( const GameObject* pGameObject, const ObjectSaveParams& params )
                    : _writer{ &params, pGameObject }
                    , _context{ makeGameObjectContext( const_cast<GameObject*>( pGameObject ), params.getPurpose(),
                                                       SW_DELEGATE_METHOD( SerializeContext::TextWriteFunction, &ReferenceWriter::writeComponent, &_writer ),
                                                       SW_DELEGATE_METHOD( SerializeContext::BinaryWriteFunction, &ReferenceWriter::writeComponentBinary, &_writer ), nullptr, {} ) }
                {
                    _context.setSchemaLayout( params._bSchemaLayout == SW_TRUE );
                    _context.setPurposeDependentOutput( params._pOutPurposeDependent );
                    // 읽기는 비운다 — 처리기가 없는 쪽은 값 형식의 함수 표(`ReflectValueOps`)가 읽는다.
                    _context.registerTextHandler( getObjectHandleTypeName(), SW_DELEGATE_METHOD( SerializeContext::TextWriteFunction, &ReferenceWriter::write, &_writer ), {} );
                    _context.registerBinaryHandler( getObjectHandleTypeName(), SW_DELEGATE_METHOD( SerializeContext::BinaryWriteFunction, &ReferenceWriter::writeBinary, &_writer ), {} );
                }

                GameObjectWriteContext( const GameObjectWriteContext& )            = delete;
                GameObjectWriteContext& operator=( const GameObjectWriteContext& ) = delete;
                GameObjectWriteContext( GameObjectWriteContext&& )                 = delete;
                GameObjectWriteContext& operator=( GameObjectWriteContext&& )      = delete;

                const SerializeContext& getContext() const { return _context; }

            private:
                const ReferenceWriter _writer;
                SerializeContext      _context;
            };

            /** @brief 글 형식(XML · JSON)의 직렬화기로 @p func( TSerializer* ) 를 부릅니다. 바이너리는 글이 아니라 @p onBinary() 입니다. 읽기 · 쓰기가 형식 갈래를 한 곳에서 고른다. */
            template <typename Func, typename BinaryFunc>
            static auto visitTextSerializer( SerializeFormat format, Func&& func, BinaryFunc&& onBinary )
            {
                switch ( format )
                {
                    case SerializeFormat::XML:
                        return func( static_cast<XMLSerializer*>( nullptr ) );
                    case SerializeFormat::JSON:
                        return func( static_cast<JSONSerializer*>( nullptr ) );
                    case SerializeFormat::Binary:
                        break;
                }
                return onBinary();
            }

            /** @brief 이 프로세스가 전용 서버로 섰으면 true 입니다. 서버 구성은 언제나, 개발 구성(Game)은 `Engine::initialize` 가 정한 역할(`target` 축 — 에디터가 띄운 Server)로 가린다. */
            static bool isServerHost()
            {
                if constexpr ( build::kWithClientCode == false )
                    return true;
                else
                    return engine::EngineScopeUtil::isEveryEngineSubsystemBound() && engine::EngineScopeUtil::getSubsystem<AssetTags>().capture().contains( AssetTags::kTargetAxis, AssetTags::kServerTarget );
            }

            /** @brief 표가 쓰이는 프로세스입니다 — 서버 코드를 지은 구성이 전용 서버로 섰을 때다. */
            static bool isTableNeeded() { return build::kWithServerCode && isServerHost(); }

            /** @brief 빌드가 이미지에 구운 표(`ClientOnlyTypeNames.gen.h`)로 이름 집합을 만듭니다(기동이 한 번 부른다). */
            static shared_ptr<const unordered_set<string>> load()
            {
                shared_ptr<unordered_set<string>> pSetName = make_shared<unordered_set<string>>();
                for ( const char* const* ppName = clientonly::kArrTypeName; *ppName != nullptr; ++ppName )
                {
                    pSetName->insert( string( *ppName ) );
                }
                return pSetName;
            }
        };

        using ClientOnlyTypeNames = EngineStartupSettings<unordered_set<string>, &ObjectStateSerializerInternal::load, &ObjectStateSerializerInternal::isTableNeeded>;
    } // namespace

    template <typename TSerializer>
    expected<string> ObjectStateSerializer::saveToText( const GameObject* pGameObject, const ObjectSaveParams& params )
    {
        if ( pGameObject == nullptr )
            return unexpected( Error{ Error::Type::InvalidArgument, "no game object to save" } );

        ObjectStateSerializerInternal::syncAttachProperties( *pGameObject, params );

        const TypeInfo* pTypeInfo = pGameObject->getTypeInfo();
        if ( pTypeInfo == nullptr )
            return unexpected( Error{ Error::Type::Unsupported, "game object has no reflected type", pGameObject->getName().c_str() } );

        // 텍스트로 저장하는 경로(씬과 프리팹 저작)는 쓰기 전에 검증한다. 결과만 남기고 저장은 그대로 한다. 바이너리(플레이, 되돌리기 스냅샷)는 검증하지 않는다.
        // 빈 필수 이름 칸도 여기서 경고로 남는다(다음 로드는 그 글을 RequiredMissing 으로 거절한다). 기본값 견본은 검증하지 않는다(`_bSkipValidation`).
        if ( params._bSkipValidation == SW_FALSE )
            (void)ObjectValidation::reportGameObject( *pGameObject, true );

        const ObjectStateSerializerInternal::GameObjectWriteContext writeContext( pGameObject, params );
        // XML · JSON 모두 실패를 까닭으로 돌려준다 — 빈 글을 실패로 읽던 호출처가 없다(로그는 무엇을 저장하던 중인지 아는 호출처가 남긴다).
        expected<string> text = TSerializer::serialize( pGameObject, *pTypeInfo, SerializeWriteParams::versioned( kObjectReflectedSchemaVersion ), writeContext.getContext() );
        if ( text.has_value() && text->empty() ) // XML 은 문서를 글로 못 쓰면 빈 글이다
            text = unexpected( Error{ Error::Type::ExternalFailure, "the document could not be written", pTypeInfo->_name.c_str() } );
        if ( text.has_value() == false )
            text.error().prependDetail( ": " ).prependDetail( pGameObject->getName().c_str() );
        return text;
    }

    template <typename DeserializeStateFunc>
    bool ObjectStateSerializer::loadStateInPlace( GameObject* pGameObject, const ObjectLoadContext& context, DeserializeStateFunc&& deserializeState )
    {
        // 제자리 읽기는 컴포넌트를 모두 비우고 다시 만든다. 동결 구간(틱 · 콜백)에서는 할 수 없다. 비우기가 지연 파괴로 가서 옛 컴포넌트가 같은 id 로
        // 남는다. 결과를 바로 반환해야 하므로 미루지 않고 거절한다. 그 안에서는 `GameObjectManager::executeOrDeferPostTick` 으로 감싸 부를 것.
        // 빈 오브젝트(씬 · 셀 짓기가 막 만든 것)는 비울 것이 없어 받는다.
        const GameObjectManager* pManager       = pGameObject->getManager();
        const bool               bHasComponents = pGameObject->getComponents().empty() == false;
        const bool               bLoadBlocked   = pManager != nullptr && ( pManager->isStructuralMutationFrozen() || ( bHasComponents && pManager->isComponentDestroyDeferred() ) );
        if ( bLoadBlocked )
        {
            SW_LOG_ERROR_ID( "ObjectStateSerializer.StateCannotLoadedDuring", "State of '%#' cannot be loaded during the component tick - defer it (executeOrDeferPostTick)", pGameObject->getName().c_str() );
            return false;
        }

        const hashed_string                              oldName = pGameObject->getName();
        vector<ObjectStateSerializerInternal::ChildLink> listChildLink;
        ObjectStateSerializerInternal::captureChildLinks( pGameObject, listChildLink );

        // 읽기 전 상태를 기록해 둔다. 실패하면 그 상태로 되돌린다. 컴포넌트도 태그도 없는 오브젝트(새로 만든 것, 씬 로드, 복제)는 기록할 것이 없다.
        vector<uint8>  previousBytes;
        ObjectIdentity previousIdentity;
        const bool     bHasState = bHasComponents || pGameObject->getTags().getTagCount() != 0;
        if ( context._bRestorePreviousOnFailure && bHasState )
        {
            previousIdentity = captureIdentity( pGameObject );
            if ( save( pGameObject, previousBytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) == false )
                previousBytes.clear();
        }
        pGameObject->clearState( GameObject::StateLoadKey{} );

        const GameObject::ScopedComponentIDRestore restoreScope( GameObject::StateLoadKey{}, pGameObject, context._pIdentity );
        ObjectStateBatch::ComponentKeyTextMap      mapKeyText; // 읽은 컴포넌트 핸들의 키 글이다. 배치가 풀지 못한 참조를 남길 때 쓴다
        SerializeContext                           serializeContext = ObjectStateSerializerInternal::makeGameObjectContext(
            pGameObject, context.getPurpose(), SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFunction, &ObjectStateSerializerInternal::ReferenceWriter::writeRuntimeComponentText ),
            {}, &mapKeyText, context._sourceName );
        serializeContext.setSchemaLayout( context.getPurpose() == SerializePurpose::Authoring ); // 쿠킹 상태는 저작 목적으로만 쓴다 — 세이브 · 스냅샷 바이트는 배치 스트림을 받지 않는다
        bool bLoaded = deserializeState( serializeContext );
        // 같은 지역 id 가 둘이면 키(`#<16진>`)가 앞의 것만 가리킨다(`ComponentStableKey::findComponent`). 손 · 병합으로 겹친 상태는 세 형식 모두 여기서 거절하고,
        // 읽은 컴포넌트를 비워 겹친 채 살아 있는 오브젝트를 남기지 않는다(씬은 읽은 원문을 보관했다가 저장 때 그대로 다시 쓴다).
        const Component* pDuplicate = bLoaded ? ComponentStableKey::findDuplicateLocalID( *pGameObject ) : nullptr;
        if ( pDuplicate != nullptr )
        {
            const string     duplicateKey = ComponentStableKey::makeKey( pDuplicate );
            const Component* pFirst       = ComponentStableKey::findComponent( pGameObject, duplicateKey );
            SW_LOG_ERROR_ID( "ObjectStateSerializer.DuplicateComponentLocalID", "'%#' 의 컴포넌트 '%#' 와 '%#' 에 같은 지역 id 가 적혀 있다(_localID %#, 키 %#) - 오브젝트 안에서 id 는 "
                                                                                "컴포넌트마다 달라야 한다. 상태를 읽지 않는다",
                             pGameObject->getName().c_str(), ComponentStableKey::getBaseName( pFirst ), ComponentStableKey::getBaseName( pDuplicate ), pDuplicate->getStoredLocalID(), duplicateKey );
            pGameObject->clearState( GameObject::StateLoadKey{} );
            bLoaded = false;
        }
        if ( bLoaded )
        {
            // 상태에 적힌 이름이다. 매니저가 유일하게 바꾸기(`finishLoad`) 전에 잡는다. 같은 배치의 이름만 남은 참조가 이 이름으로 찾는다.
            const hashed_string savedName = pGameObject->getName();
            ObjectStateSerializerInternal::finishLoad( pGameObject, oldName );
            const uint64 savedID = ObjectStateSerializerInternal::resolveSavedID( context );
            if ( context._pBatch != nullptr )
            {
                context._pBatch->addLoadedState( pGameObject, savedID, savedName, context );
                context._pBatch->addComponentKeyTexts( std::move( mapKeyText ) );
            }
            else
            {
                // 혼자 읽는 상태도 같은 규칙으로 연결한다. 같은 실행의 상태라 다른 오브젝트는 매니저의 런타임 id 로 찾는다.
                ObjectStateBatch single( ObjectIDSpace::Live );
                single.addLoadedState( pGameObject, savedID, savedName, context );
                single.addComponentKeyTexts( std::move( mapKeyText ) );
                single.finishLive();
            }
        }
        else if ( previousBytes.empty() == false )
        {
            SW_LOG_WARNING_ID( "ObjectStateSerializer.StateCouldNotRead", "State of '%#' could not be read - it is restored to what it was before the load", oldName.c_str() );
            ObjectLoadContext restoreContext{ SerializePurpose::Snapshot };
            restoreContext._pIdentity                 = &previousIdentity;
            restoreContext._bRestorePreviousOnFailure = SW_FALSE;
            if ( load( pGameObject, previousBytes.data(), previousBytes.size(), restoreContext ) == 0 )
                SW_LOG_ERROR_ID( "ObjectStateSerializer.StateCouldNotRestored", "State of '%#' could not be restored either - the object is left empty", oldName.c_str() );
        }
        ObjectStateSerializerInternal::restoreChildLinks( pGameObject, listChildLink );
        return bLoaded;
    }

    template <typename TSerializer, bool bRequireComplete>
    bool ObjectStateSerializer::loadFromDetachedText( GameObject* pGameObject, string_view text, const ObjectLoadContext& context )
    {
        if ( pGameObject == nullptr || text.empty() )
            return false;

        const TypeInfo* pTypeInfo = pGameObject->getTypeInfo();
        if ( pTypeInfo == nullptr )
            return false;

        // 필수 칸은 합친 상태 글(프리팹 기반 + override · 변형)에서 읽기 전에 본다 — 빠지거나 빈 이름이면 오브젝트를 건드리지 않고 실패다.
        // XML · JSON 이 이 한 자리를 지난다(형식은 문서를 여는 법만 가른다). 떠 둔 상태의 복원(`restore`)은 보지 않는다.
        if ( bRequireComplete && ObjectStateSerializerInternal::reportSourceErrorsOnLoad<TSerializer>( *pTypeInfo, text ) == false )
            return ObjectStateSerializerInternal::reportSourceOnFailure( false, *pGameObject, context );

        // 저작 로드(씬 · 프리팹 파일)는 모르는 속성 · 자식을 거절한다. 칸 이름을 바꾼 뒤 옛 이름이 남은 파일이 기본값으로 조용히 읽히면 안 된다(JSON 읽기와 같은 판정).
        // 떠 둔 상태의 복원(되돌리기 · 플레이 종료 · 핫 리로드)만 지운 칸을 경고하고 버린다. 그 사이 PROPERTY 를 지웠어도 복원은 되어야 한다.
        constexpr ReadStrictness kStrictness = bRequireComplete ? ReadStrictness::Strict : ReadStrictness::Soft;
        const bool               bLoaded     = loadStateInPlace( pGameObject, context, [&]( const SerializeContext& serializeContext )
        {
            if ( TSerializer::deserialize( pGameObject, *pTypeInfo, text, SerializeReadParams::versioned( kObjectReflectedSchemaVersion, kStrictness ), serializeContext ).isRead() == false )
                return false;
            if ( bRequireComplete == false || ObjectStateSerializerInternal::areComponentsAccepted( *pGameObject ) )
                return true;
            // 거절한 값을 든 컴포넌트를 남기지 않는다 — 남기면 다음 읽기가 그 값을 되돌릴 상태로 떠 둔다.
            pGameObject->clearState( GameObject::StateLoadKey{} );
            return false;
        } );
        return ObjectStateSerializerInternal::reportSourceOnFailure( bLoaded, *pGameObject, context );
    }

    template <bool bRequireComplete>
    bool ObjectStateSerializer::loadFromText( GameObject* pGameObject, string_view text, SerializeFormat format, const ObjectLoadContext& context )
    {
        return ObjectStateSerializerInternal::visitTextSerializer( format, [&]( auto* pSerializerTag )
        {
            using TSerializer = std::remove_pointer_t<decltype( pSerializerTag )>;
            return loadFromDetachedText<TSerializer, bRequireComplete>( pGameObject, text, context );
        }, []
        {
            SW_LOG_ERROR_ID( "ObjectStateSerializer.BinaryStateAsText", "Binary state is not text - read it with the byte buffer load" );
            return false;
        } );
    }

    expected<string> ObjectStateSerializer::save( const GameObject* pGameObject, SerializeFormat format, const ObjectSaveParams& params )
    {
        return ObjectStateSerializerInternal::visitTextSerializer( format, [&]( auto* pSerializerTag )
        {
            using TSerializer = std::remove_pointer_t<decltype( pSerializerTag )>;
            return saveToText<TSerializer>( pGameObject, params );
        }, []() -> expected<string>
        {
            return unexpected( Error{ Error::Type::InvalidArgument, "binary state is not text - write it with the byte buffer save" } );
        } );
    }

    bool ObjectStateSerializer::save( const GameObject* pGameObject, vector<uint8>& outBuffer, const ObjectSaveParams& params )
    {
        if ( pGameObject == nullptr )
            return false;

        ObjectStateSerializerInternal::syncAttachProperties( *pGameObject, params );

        const TypeInfo* pTypeInfo = pGameObject->getTypeInfo();
        if ( pTypeInfo == nullptr )
            return false;

        ByteWriter writer( outBuffer );

        // 부모는 따로 적지 않는다. 씬 컴포넌트의 부착 필드(`_attachOwnerID`, `_attachComponent`)로 상태 안에 들어 있다.
        // 본문 크기를 앞에 둔다. 세이브 게임은 오브젝트를 이어 붙여 놓고 하나씩 끊어 읽는다.
        const size_t sizeHeaderPosition = writer.getByteCount();
        writer.writePod( static_cast<uint32>( 0 ) );

        const size_t                                                bodyStart = writer.getByteCount();
        const ObjectStateSerializerInternal::GameObjectWriteContext writeContext( pGameObject, params );
        if ( BinarySerializer::serialize( pGameObject, *pTypeInfo, outBuffer, SerializeWriteParams::versioned( kObjectReflectedSchemaVersion ), writeContext.getContext() ) == false )
            return false;
        writer.writePodAt( sizeHeaderPosition, static_cast<uint32>( writer.getByteCount() - bodyStart ) );

        return true;
    }

    bool ObjectStateSerializer::collectReferencedIDs( const GameObject* pGameObject, const ObjectSavedIDMap* pMapSavedID, vector<uint64>& outListReferencedID )
    {
        ObjectSaveParams params{ SerializePurpose::Authoring };
        params._pMapSavedID          = pMapSavedID;
        params._pOutListReferencedID = &outListReferencedID;
        vector<uint8> stateBytes;
        return save( pGameObject, stateBytes, params );
    }

    size_t ObjectStateSerializer::load( GameObject* pGameObject, const uint8* pData, size_t size, const ObjectLoadContext& context )
    {
        const bool bInvalidLoadArguments = pGameObject == nullptr || pData == nullptr || size == 0;
        if ( bInvalidLoadArguments )
            return 0;

        const TypeInfo* pTypeInfo = pGameObject->getTypeInfo();
        if ( pTypeInfo == nullptr )
            return 0;

        ByteReader         reader( pData, size );
        const uint32       bodySize = reader.readPod<uint32>();
        const uint8* const pBody    = reader.readView( bodySize ); // 크기는 뺄셈으로 견준다 — 더해 견주면 32 비트 size_t(웹)에서 넘친다
        if ( reader.hasFailed() )
            return 0;

        const bool bLoaded = loadStateInPlace( pGameObject, context, [&]( const SerializeContext& serializeContext )
        {
            return BinarySerializer::deserialize( pGameObject, *pTypeInfo, pBody, bodySize, SerializeReadParams::versioned( kObjectReflectedSchemaVersion, ReadStrictness::Soft ), serializeContext ).isRead();
        } );
        return ObjectStateSerializerInternal::reportSourceOnFailure( bLoaded, *pGameObject, context ) ? reader.getOffset() : 0;
    }

    bool ObjectStateSerializer::load( GameObject* pGameObject, string_view text, SerializeFormat format, const ObjectLoadContext& context )
    {
        return loadFromText<true>( pGameObject, text, format, context );
    }

    bool ObjectStateSerializer::restore( GameObject* pGameObject, string_view text, SerializeFormat format, const ObjectLoadContext& context )
    {
        return loadFromText<false>( pGameObject, text, format, context );
    }

    ObjectIdentity ObjectStateSerializer::captureIdentity( const GameObject* pGameObject )
    {
        ObjectIdentity identity;
        captureIdentity( pGameObject, identity );
        return identity;
    }

    void ObjectStateSerializer::captureIdentity( const GameObject* pGameObject, ObjectIdentity& outIdentity )
    {
        outIdentity._objectID = 0;
        outIdentity._listComponent.clear(); // 용량은 남긴다 — 오브젝트를 돌며 같은 그릇에 뜨는 쪽(`GameStateSnapshot::serializeGameObjects`)이 오브젝트마다 목록을 잡지 않게
        if ( pGameObject == nullptr )
            return;

        outIdentity._objectID = pGameObject->getObjectID();
        outIdentity._listComponent.reserve( pGameObject->getComponents().size() );
        for ( const Component* pComp : pGameObject->getComponents() )
        {
            if ( pComp == nullptr || pComp->isPartOfSavedState() == false )
                continue;
            // 타입 정규 이름으로 적는다. 복원할 때(`takeRestoredComponentID`) 새 컴포넌트의 타입 정규 이름과 비교한다. 컴포넌트 이름을 적으면 이름을 붙인
            // 컴포넌트는 id 를 되찾지 못해 되돌리기 뒤 핸들이 끊기고, 짧은 타입 이름을 적으면 이름이 같은 다른 타입이 id 를 가져간다.
            // 타입 정보가 없으면(모듈이 내려감) 빈 값이고, 복원은 빈 값을 맞추지 않는다(그 컴포넌트는 새 id 를 받는다).
            const TypeInfo* pTypeInfo = pComp->getCachedTypeInfo();
            outIdentity._listComponent.push_back( ObjectIdentity::ComponentEntry{ pTypeInfo != nullptr ? pTypeInfo->_fullyQualifiedName : hashed_string{}, pComp->getComponentID(),
                                                                                  ComponentStableKey::makeKey( pComp ) } );
        }
    }

    void ObjectStateSerializer::writeIdentity( const ObjectIdentity& identity, vector<uint8>& outBuffer )
    {
        ByteWriter writer( outBuffer );
        writer.writePod( identity._objectID );
        writer.writePod( static_cast<uint32>( identity._listComponent.size() ) );
        for ( const ObjectIdentity::ComponentEntry& entry : identity._listComponent )
        {
            writer.writeString( entry._typeFullyQualifiedName.c_str() );
            writer.writePod( entry._componentID );
            writer.writeString( entry._stableKey.c_str() );
        }
    }

    size_t ObjectStateSerializer::readIdentity( const uint8* pData, size_t size, ObjectIdentity& outIdentity )
    {
        outIdentity = ObjectIdentity{};
        if ( pData == nullptr || size == 0 )
            return 0;

        // 항목 하나는 적어도 이름 길이(4)와 ID(8)와 키 길이(4)를 합친 바이트다. 남은 바이트로 담을 수 없는 개수는 망가진 데이터이고,
        // 그대로 `reserve` 하면 그 한 줄이 먼저 터지므로 `readCount` 로 거른다.
        constexpr size_t kMinBytesPerEntry = sizeof( uint32 ) + sizeof( uint64 ) + sizeof( uint32 );

        ByteReader   reader( pData, size );
        const uint64 loadedObjectID = reader.readPod<decltype( outIdentity._objectID )>();
        const uint32 componentCount = reader.readCount( kMinBytesPerEntry );
        if ( reader.hasFailed() )
            return 0;
        outIdentity._objectID = loadedObjectID;

        outIdentity._listComponent.reserve( componentCount );
        for ( uint32 entryIndex = 0; entryIndex < componentCount; ++entryIndex )
        {
            ObjectIdentity::ComponentEntry entry;
            const string_view              typeName = reader.readStringView(); // 컴포넌트마다 도는 길이라 형식 이름 글을 복사하지 않는다
            entry._componentID                      = reader.readPod<decltype( entry._componentID )>();
            entry._stableKey                        = reader.readString();
            const bool bEntryRead                   = reader.hasFailed() == false;
            if ( bEntryRead == false )
                return 0;
            entry._typeFullyQualifiedName = hashed_string( typeName );
            outIdentity._listComponent.push_back( std::move( entry ) );
        }
        return reader.getOffset();
    }

    uint64 ObjectStateSerializer::getProcessToken()
    {
        static const uint64 s_processToken = ObjectStateSerializerInternal::makeProcessToken();
        return s_processToken;
    }

    // ======================================================================
    // ObjectStateBatch: 모두 읽은 뒤 부착을 한 번에 연결한다
    // ======================================================================

    ObjectStateBatch::ObjectStateBatch( ObjectIDSpace idSpace )
        : _listEntry{}
        , _mapSavedIDToObject{}
        , _mapSavedNameToEntry{}
        , _mapComponentKeyText{}
        , _externalResolver{}
        , _finishCursor{ 0 }
        , _finishPass{ FinishPass::Name }
        , _idSpace{ idSpace }
        , _bFinished{ SW_FALSE }
        , _bReferencesResolved{ SW_TRUE }
    {
    }

    ObjectStateBatch::~ObjectStateBatch()
    {
        // 기록만 하고 연결하지 않으면 그 오브젝트들은 루트로 남는다. 부른 쪽이 `finish` 를 빠뜨린 것이다.
        SW_ASSERT( _listEntry.empty() || _bFinished );
    }

    void ObjectStateBatch::addReferenceTarget( GameObject* pObject, uint64 savedID, const hashed_string& savedName )
    {
        Entry entry;
        entry._pObject   = pObject;
        entry._savedID   = savedID;
        entry._savedName = savedName;
        addEntry( entry );
    }

    void ObjectStateBatch::addLoadedState( GameObject* pObject, uint64 savedID, const hashed_string& savedName, const ObjectLoadContext& context )
    {
        Entry entry;
        entry._pObject                = pObject;
        entry._savedID                = savedID;
        entry._savedName              = savedName;
        entry._bExternalParentAllowed = context._bExternalParentAllowed;
        entry._loadedPurpose          = context.getPurpose();
        entry._savedIDScope           = context._savedIDScope;
        entry._sourceName             = hashed_string( ObjectStateSerializerInternal::getSourceLabel( context._sourceName ) );
        addEntry( entry );
    }

    void ObjectStateBatch::addComponentKeyTexts( ComponentKeyTextMap mapKeyText )
    {
        for ( auto& [keyHash, keyText] : mapKeyText )
        {
            _mapComponentKeyText.emplace( keyHash, std::move( keyText ) );
        }
    }

    void ObjectStateBatch::addEntry( const Entry& entry )
    {
        if ( entry._pObject == nullptr )
            return;
        SW_ASSERT( _bFinished == false );

        // 하나짜리 배치는 색인을 만들지 않는다 — 둘째가 올 때 첫째부터 넣는다.
        if ( _listEntry.size() == 1 )
            indexEntry( 0 );
        _listEntry.push_back( entry );
        if ( _listEntry.size() > 1 )
            indexEntry( static_cast<uint32>( _listEntry.size() - 1 ) );
    }

    void ObjectStateBatch::indexEntry( uint32 entryIndex )
    {
        // 같은 id 나 이름이 둘이면 먼저 기록된 것을 쓴다(문서에 이름이 겹친 씬 오브젝트가 있을 수 있다).
        const Entry& entry = _listEntry[entryIndex];
        if ( entry._savedID != 0 )
            _mapSavedIDToObject.emplace( entry._savedID, entry._pObject );
        if ( entry._savedName.empty() == false )
            _mapSavedNameToEntry.emplace( entry._savedName, entryIndex );
    }

    bool ObjectStateBatch::finish()
    {
        (void)advanceFinish( FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다. 이미 끝났거나 버린 배치면 할 일이 없다
        return _bReferencesResolved;
    }

    bool ObjectStateBatch::advanceFinish( const FrameTimeBudget& budget )
    {
        _bFinished = SW_TRUE;
        while ( _finishPass != FinishPass::Done )
        {
            while ( _finishCursor < _listEntry.size() )
            {
                finishEntry( _listEntry[_finishCursor] );
                ++_finishCursor;
                if ( budget.isExhausted() )
                    return false;
            }
            _finishCursor = 0;
            _finishPass   = static_cast<FinishPass>( static_cast<uint8>( _finishPass ) + 1 );
        }
        return true;
    }

    void ObjectStateBatch::finishEntry( const Entry& entry )
    {
        const bool bStateLoaded = entry._loadedPurpose.has_value(); // 가리킴 대상으로만 기록한 오브젝트는 읽은 배치가 이미 이었다
        switch ( _finishPass )
        {
            case FinishPass::Name:
            {
                restoreEntryName( entry );
                break;
            }
            case FinishPass::Attach:
            {
                // 모든 오브젝트가 생긴 뒤라 자식이 부모보다 먼저 읽혔어도 부모를 찾는다.
                if ( bStateLoaded )
                    resolveEntry( entry );
                break;
            }
            case FinishPass::Reference:
            {
                // 부착과 같은 규칙으로 저장된 id 를 이 실행의 오브젝트로 옮긴다. 가리키던 오브젝트가 나중에 읽혔어도 찾는다.
                if ( bStateLoaded )
                    _bReferencesResolved = resolveObjectReferences( entry ) && _bReferencesResolved;
                break;
            }
            case FinishPass::PostLoad:
            {
                if ( bStateLoaded )
                    postLoadEntry( entry );
                break;
            }
            case FinishPass::Validate:
            {
                // 결과는 `SceneValidationIssuesSubsystem` 로 간다(맵 검사, `ReflectionValidation`). 값을 고치거나 로드를 멈추지 않는다.
                // 씬 밖 매니저(복원 검증 · 프리팹 원형 · 기본값 견본)는 건너뛴다. 결과 표는 그 매니저와 함께 버려지고, 같은 상태를 받는 산 오브젝트의 배치가
                // 다시 검증한다 — 남기면 같은 경고가 두 번 찍히고 복원마다 검증을 두 번 돈다.
                const GameObjectManager* pManager       = entry._pObject->getManager();
                const bool               bScratchObject = pManager != nullptr && pManager->isTransient();
                const bool               bValidate      = bStateLoaded && entry._pObject->isPendingDestroy() == false && bScratchObject == false;
                if ( bValidate )
                    (void)ObjectValidation::reportGameObject( *entry._pObject, true );
                break;
            }
            case FinishPass::Done:
            {
                break;
            }
        }
    }

    void ObjectStateBatch::restoreEntryName( const Entry& entry )
    {
        // 읽는 동안 다른 오브젝트가 잠시 차지하고 있던 저장된 이름이 이제 비었으면 되찾는다. 플레이 중 이름을 서로 바꾼 오브젝트를 되돌리면 앞의 것이 뒤의 것 이름을
        // 잠시 차지하고 있어서, 이 단계가 없으면 앞의 것이 영영 `Left_2` 로 남는다. 아직 차지한 오브젝트가 있으면 그대로 둔다.
        GameObject* pObject = entry._pObject;
        // 상태 읽기는 형제 순서(`_siblingOrder` PROPERTY)를 세터 없이 쓴다(리플렉션 쓰기라 형식으로 막지 못한다). 구조 세대를 여기서 올린다.
        if ( pObject->getManager() != nullptr )
            pObject->getMutableManager()->notifyStructureChanged();
        const bool bSkipRename = pObject->getManager() == nullptr || pObject->isPendingDestroy() || entry._savedName.empty() || pObject->getName() == entry._savedName;
        if ( bSkipRename == false )
            pObject->setName( entry._savedName ); // 아직 다른 오브젝트가 사용 중이면 매니저가 현재 이름(번호)을 그대로 둔다
    }

    void ObjectStateBatch::postLoadEntry( const Entry& entry )
    {
        // 값을 다 읽고 연결했다. 컴포넌트가 값을 에셋으로 바꾼다(`Component::onPostLoad`, 편집 중에도). 부착과 핸들이 해석된 뒤라 그것을 읽어도
        // 이 실행의 오브젝트다(언리얼의 `PostLoad` 도 패키지의 오브젝트를 모두 읽고 연결한 뒤에 온다).
        if ( entry._pObject->isPendingDestroy() )
            return;
        // 읽은 태그를 색인에 넣는다(비었으면 읽기 전에 이미 뺐다 — `GameObject::clearState`). 정렬 · 유일은 읽기 끝이 세웠다(`TagContainer` 의 `SW_SERIALIZE_POST_READ`).
        const bool bIndexTags = entry._pObject->getManager() != nullptr && entry._pObject->getTags().getTagCount() != 0;
        if ( bIndexTags )
            entry._pObject->getMutableManager()->registerObjectTags( *entry._pObject );
        for ( Component* pComp : entry._pObject->getComponents() )
        {
            if ( pComp == nullptr || pComp->isPendingDestroy() )
                continue;
            GameObjectManager* pManager = entry._pObject->getMutableManager();
            if ( pManager != nullptr )
                pManager->postLoadComponent( *pComp ); // 씬을 짓는 배치 안이면 등록과 함께 배치 끝까지 미룬다
            else
                pComp->dispatchPostLoad();
        }
    }

    void ObjectStateBatch::finishLive()
    {
        SW_ASSERT( _idSpace == ObjectIDSpace::Live );
        (void)finish();
    }

    bool ObjectStateBatch::resolveObjectReferences( const Entry& entry ) const
    {
        GameObject* pObject = entry._pObject;
        // 상태를 읽지 않은 항목(`addReferenceTarget`)의 값은 이 배치가 읽은 것이 아니다. 옮기면 살아 있는 참조를 망친다.
        if ( pObject->isPendingDestroy() || entry._loadedPurpose.has_value() == false )
            return true;

        // 읽지 않은 필드(NoSave, 저작 읽기의 RuntimeState)는 현재 실행의 값이다 — 읽기와 같은 판정(`shouldSerializeProperty`)으로 거른다.
        const SerializeContext& context = SerializeContext::getDefault( *entry._loadedPurpose );
        auto                    filter  = [&context]( const TypeInfo& owner, const PropertyInfo& prop )
        { return PropertySerializer::shouldSerializeProperty( owner, prop, context ); };
        const TypeRegistry& registry = context.getTypeRegistry();
        auto                remap    = [this, &entry]( const GameObjectHandle& savedHandle, const PropertyInfo& )
        { return resolveObjectReference( savedHandle, entry._savedIDScope ); };
        ReflectLeafRemapVisitor<GameObjectHandle, decltype( filter ), decltype( remap )> objectVisitor( registry, ObjectStateSerializerInternal::getObjectHandleTypeName(), filter, remap );

        // 컴포넌트 핸들은 오브젝트 핸들과 같은 깊이를 같은 방식으로 내려가되, 잎이 든 필드의 대상 타입을 확인한다.
        bool bInvalid       = false;
        auto remapComponent = [this, &entry, &registry, &bInvalid]( const ComponentHandle& savedHandle, const PropertyInfo& leafProperty )
        { return resolveComponentReference( entry, registry, savedHandle, leafProperty, bInvalid ); };
        ReflectLeafRemapVisitor<ComponentHandle, decltype( filter ), decltype( remapComponent )> componentVisitor( registry, ObjectStateSerializerInternal::getComponentHandleTypeName(), filter,
                                                                                                                   remapComponent );

        bool bAllRemapped = ObjectStateSerializerInternal::visitAllProperties( registry, objectVisitor, pObject, _idSpace, "object handles" );
        bAllRemapped      = ObjectStateSerializerInternal::visitAllProperties( registry, componentVisitor, pObject, _idSpace, "component handles" ) && bAllRemapped;
        // 대상이 있는데 대상 타입이 아닌 핸들(`resolveComponentReference` 가 이유를 로그에 남겼다)은 어느 id 공간이든 로드 오류다.
        return bAllRemapped && bInvalid == false;
    }

    ComponentHandle ObjectStateBatch::resolveComponentReference( const Entry& entry, const TypeRegistry& registry, ComponentHandle savedHandle, const PropertyInfo& leafProperty,
                                                                 bool& outbInvalid ) const
    {
        if ( savedHandle.getComponentID() == 0 )
            return ComponentHandle{}; // 대상 없음(`0:0`)

        // 형태는 값이 말한다(`isComponentKeyHash`): 파일 형태는 `{오브젝트의 저장 id, 키 해시}` 이고, 오브젝트 자리가 0 이면 이 오브젝트 자신이다
        // (부착의 "소유자 필드가 비면 자기 자신" 과 같은 규칙). 런타임 형태는 이 실행의 id 라서 같은 실행의 상태(Live)에서만 뜻이 있다.
        const Component* pTarget = nullptr;
        if ( ObjectStateSerializerInternal::isComponentKeyHash( savedHandle.getComponentID() ) )
        {
            GameObject* pTargetObject = savedHandle.objectID() == 0 ? entry._pObject : findBySavedID( savedHandle.objectID() ^ entry._savedIDScope );
            // 같은 실행의 상태면 배치 밖도 런타임 id 로 찾는다(부착의 `findAttachOwner` 와 같은 규칙). 풀지 못해 남긴 참조가 스냅샷을 지나면 런타임 id 로 온다.
            const bool bLiveLookup = _idSpace == ObjectIDSpace::Live && entry._pObject->getManager() != nullptr;
            if ( pTargetObject == nullptr && bLiveLookup )
                pTargetObject = entry._pObject->getMutableManager()->findGameObjectByID( savedHandle.objectID() );
            if ( pTargetObject == nullptr )
                return ComponentHandle{}; // 파일 밖(또는 이 배치에 없는) 오브젝트다. 약한 참조라서 사라진 대상은 정상 값이다
            pTarget = ObjectStateSerializerInternal::findComponentByKeyHash( pTargetObject, savedHandle.getComponentID() );
            if ( pTarget == nullptr )
            {
                // 대상 오브젝트는 있는데 그 키의 컴포넌트가 없다 — 대상의 지역 id 를 손 · 병합으로 바꿨거나, 모르는 타입의 자리(`MissingComponent`)이거나, 원형에서 지워졌다.
                // 비우지 않고 키 해시 그대로 남긴다. 비우면 다음 저장이 `0:0` 을 적어 id 를 되돌려도 참조가 돌아오지 않는다(유니티 Missing 참조는 fileID 가 남고, 언리얼은
                // placeholder 가 경로를 보존한다). 부착의 `keepUnresolvedAttach` 와 같은 규칙이다. 남긴 핸들은 런타임 id 가 아니라 찾으면 nullptr 이므로 다른 타입을 가리키는 일이
                // 없고, 그 키의 컴포넌트가 돌아오면(id 를 되돌림 · 모듈이 돌아옴) 다음 로드가 푼다.
                // 키 글은 매니저가 기억해 다음 저장이 같은 글(바이트는 같은 지역 id)로 쓴다.
                const auto  keyIt    = _mapComponentKeyText.find( savedHandle.getComponentID() );
                const bool  bKeyText = keyIt != _mapComponentKeyText.end();
                const utf8* pKeyText = bKeyText ? keyIt->second.c_str() : "?";
                if ( bKeyText && entry._pObject->getMutableManager() != nullptr )
                    entry._pObject->getMutableManager()->rememberComponentKey( savedHandle.getComponentID(), keyIt->second );
                if ( pTargetObject->getComponent<MissingComponent>() != nullptr )
                {
                    SW_LOG_WARNING_ID( "Object.HandleKeptForMissingComponent", "Handle '%#' of '%#' keeps its reference to '%#' of '%#' - that object has a component of unknown type, saving writes the "
                                                                               "reference back unchanged (source: %#)",
                                       leafProperty._name.c_str(), entry._pObject->getName().c_str(), pKeyText, pTargetObject->getName().c_str(), entry._sourceName.c_str() );
                }
                else
                {
                    SW_LOG_WARNING_ID( "Object.HandleTargetGone", "'%#' 의 핸들 '%#' 가 가리키는 컴포넌트 '%#'(키 해시 %#)가 '%#' 에 없다 - 참조를 지우지 않고 남기며 저장이 그대로 다시 쓴다. "
                                                                  "대상의 _localID 가 바뀌었는지 본다(출처: %#)",
                                       entry._pObject->getName().c_str(), leafProperty._name.c_str(), pKeyText, savedHandle.getComponentID(), pTargetObject->getName().c_str(), entry._sourceName.c_str() );
                }
                return ComponentHandle::makeOwned( pTargetObject->getObjectID(), savedHandle.getComponentID() );
            }
        }
        else if ( _idSpace == ObjectIDSpace::Saved )
        {
            // 런타임 id 를 파일 id 공간으로 읽을 수 없다. 이 실행의 컴포넌트 id 가 우연히 같은 값을 받은 다른 컴포넌트를 가리키므로 비우고 조용히 넘기지 않는다.
            SW_LOG_ERROR_ID( "Object.HandleHoldsRuntimeID", "Handle '%#' of '%#' holds a runtime component id but is read as a saved file - write it with a saved id table, as a prefab or as a save game "
                                                            "(object %#, component %#) - the load fails (source: %#)",
                             leafProperty._name.c_str(), entry._pObject->getName().c_str(), savedHandle.objectID(), savedHandle.getComponentID(), entry._sourceName.c_str() );
            outbInvalid = true;
            return ComponentHandle{};
        }
        else
        {
            const GameObjectManager* pManager = entry._pObject->getManager();
            pTarget                           = pManager != nullptr ? pManager->resolveComponent( savedHandle ) : nullptr;
            if ( pTarget == nullptr )
                return savedHandle; // 사라진 대상: 같은 실행에서는 id 가 다시 쓰이지 않으므로 그대로 두면 찾을 때 nullptr 이다
        }

        // 대상 타입 확인. 타입 없는 핸들(대상 타입이 비었다)이나 모르는 타입은 확인할 수 없으므로 오류다 — 파서가 막는 모양이라 손으로 만든 타입 정보다.
        const TypeInfo* pTargetType = leafProperty._handleTargetTypeName.empty() ? nullptr : registry.findType( leafProperty._handleTargetTypeName );
        const TypeInfo* pActualType = pTarget->getTypeInfo();
        const bool      bTypesKnown = pTargetType != nullptr && pActualType != nullptr;
        if ( bTypesKnown == false || pActualType->isDerivedFrom( pTargetType ) == false )
        {
            SW_LOG_ERROR_ID( "Object.HandleWrongTargetType", "Handle '%#' of '%#' must point at a '%#' but points at a '%#' (component '%#') - the load fails (source: %#)", leafProperty._name.c_str(),
                             entry._pObject->getName().c_str(), leafProperty._handleTargetTypeName.empty() ? "?" : leafProperty._handleTargetTypeName.c_str(),
                             pActualType != nullptr ? pActualType->_fullyQualifiedName.c_str() : "?", ComponentStableKey::makeKey( pTarget ).c_str(), entry._sourceName.c_str() );
            outbInvalid = true;
            return ComponentHandle{};
        }
        return pTarget->getHandle();
    }

    GameObjectHandle ObjectStateBatch::resolveObjectReference( GameObjectHandle savedHandle, uint64 savedIDScope ) const
    {
        if ( savedHandle.isValid() == false )
            return GameObjectHandle{};
        const GameObject* pReferent = findBySavedID( savedHandle.value() ^ savedIDScope );
        if ( pReferent != nullptr )
            return pReferent->getHandle();
        // 같은 실행의 상태면 배치 밖의 런타임 id 그대로다. 그 오브젝트가 살아 있으면 그것이고, 사라졌으면 id 가 다시 쓰이지 않으므로 아무것도 아니다.
        if ( _idSpace == ObjectIDSpace::Live )
            return savedHandle;
        // 파일 id 가 이 배치에 없다. 이 실행에서 같은 값은 다른 오브젝트다(언리얼의 Instigator 처럼 파일 밖을 가리키는 런타임 참조는 남지 않는다).
        return GameObjectHandle{};
    }

    GameObject* ObjectStateBatch::findBySavedID( uint64 savedID ) const
    {
        const bool bOnlyEntry = savedID != 0 && _listEntry.size() == 1 && _listEntry[0]._savedID == savedID;
        if ( bOnlyEntry )
            return _listEntry[0]._pObject;
        const auto mapIt = _mapSavedIDToObject.find( savedID );
        if ( mapIt != _mapSavedIDToObject.end() )
            return mapIt->second;
        return savedID != 0 && _externalResolver.isBound() ? _externalResolver( savedID, hashed_string{} ) : nullptr;
    }

    GameObject* ObjectStateBatch::findBySavedName( const hashed_string& savedName ) const
    {
        const bool bOnlyEntry = savedName.empty() == false && _listEntry.size() == 1 && _listEntry[0]._savedName == savedName;
        if ( bOnlyEntry )
            return _listEntry[0]._pObject;
        const auto mapIt = _mapSavedNameToEntry.find( savedName );
        if ( mapIt != _mapSavedNameToEntry.end() )
            return _listEntry[mapIt->second]._pObject;
        return savedName.empty() == false && _externalResolver.isBound() ? _externalResolver( 0, savedName ) : nullptr;
    }

    GameObject* ObjectStateBatch::findAttachOwner( const Entry& entry, const hashed_string& ownerName, uint64 ownerID ) const
    {
        if ( ownerID == 0 )
        {
            // 소유자 필드가 비었으면 자기 자신이다(같은 오브젝트 안의 부착은 소유자 필드를 비워 쓴다).
            if ( ownerName.empty() )
                return entry._pObject;
            // 이름만 남은 다른 오브젝트의 부모다. 찾지 못한 참조를 다른 id 공간으로 옮겨 적으면 id 를 비운다(`SceneComponent::syncAttachSerializeProperties`).
            // 이 배치의 저장된 이름에서만 찾는다. 매니저에서 찾으면 유일하게 바뀐 이름 때문에 다른 오브젝트에 붙는다.
            return findBySavedName( ownerName );
        }
        if ( ownerID == entry._savedID )
            return entry._pObject;

        GameObject* pOwner = findBySavedID( ownerID );
        if ( pOwner != nullptr )
            return pOwner;
        // 같은 실행의 상태면 배치 밖(이미 살아 있는 부모, 되돌리기, 복제)도 런타임 id 로 찾는다. 파일 id 는 이 실행의 id 와 우연히 같을 수 있어 찾지 않는다.
        if ( _idSpace == ObjectIDSpace::Live && entry._pObject->getManager() != nullptr )
            return entry._pObject->getMutableManager()->findGameObjectByID( ownerID );
        return nullptr;
    }

    void ObjectStateBatch::resolveEntry( const Entry& entry ) const
    {
        GameObject* pObject = entry._pObject;
        if ( pObject->isPendingDestroy() )
            return;

        for ( Component* pComp : pObject->getComponents() )
        {
            const bool bSkipNonSceneChild = pComp == nullptr || pComp->isPendingDestroy() || pComp->isSceneComponent() == false;
            if ( bSkipNonSceneChild )
                continue;
            SceneComponent*                 pScene    = static_cast<SceneComponent*>( pComp );
            SceneComponent::AttachReference reference = pScene->getLoadedAttachReference();
            if ( reference._componentKey.empty() )
                continue; // 루트
            if ( ComponentStableKey::parseKey( reference._componentKey.view() ).has_value() == false )
            {
                // 옛 순번 키(`이름#n`)는 받지 않는다 — 앞 형제를 지우면 다른 컴포넌트에 붙는다. 저장소의 씬 · 프리팹은 id 키로 옮겼다.
                SW_LOG_ERROR_ID( "ObjectStateSerializer.AttachKeyNotKeyed", "'%#' attaches to component '%#', which is not a component id key (#<16 hex>) - old index keys (Name#n) are no longer read (source: %#)",
                                 pObject->getName().c_str(), reference._componentKey.c_str(), entry._sourceName.c_str() );
                continue;
            }
            reference._idSpace = _idSpace;
            if ( reference._ownerID != 0 )
                reference._ownerID ^= entry._savedIDScope; // 내부 씬의 파일 id → 이 배치의 평평한 id

            GameObject* pOwner    = findAttachOwner( entry, reference._ownerName, reference._ownerID );
            const bool  bExternal = pOwner != pObject;
            if ( bExternal && entry._bExternalParentAllowed == false )
            {
                // 프리팹 루트에는 부모가 없다. 프리팹을 쓰는 쪽은 다른 오브젝트로의 부착을 싣지 않는다(`ObjectSaveParams::_bOmitExternalParent`).
                SW_LOG_WARNING_ID( "ObjectStateSerializer.PrefabStateCarriesParent", "Prefab state of '%#' carries a parent reference to '%#' (id %#, %#) - a prefab root has no parent, the reference is dropped (source: %#)",
                                   pObject->getName().c_str(), reference._ownerName.empty() ? "?" : reference._ownerName.c_str(), reference._ownerID,
                                   reference._componentKey.c_str(), entry._sourceName.c_str() );
                continue;
            }

            Component*      pParentComp     = ( pOwner != nullptr ) ? ComponentStableKey::findComponent( pOwner, reference._componentKey.c_str() ) : nullptr;
            SceneComponent* pParent         = ( pParentComp != nullptr && pParentComp->isSceneComponent() ) ? static_cast<SceneComponent*>( pParentComp ) : nullptr;
            const bool      bParentAttached = pParent != nullptr && pParent != pScene && pScene->attachToComponent( pParent );
            if ( bParentAttached )
                continue;

            // 찾지 못했다. 지우지 않고 남긴다. 다음 저장이 그대로 다시 쓰고, 부모가 돌아오면(프리팹을 되찾은 경우) 다음 로드가 붙인다.
            SW_LOG_WARNING_ID( "ObjectStateSerializer.KeepsParentReferenceId", "'%#' keeps its parent reference to '%#' (id %#, %#) - the parent is not loaded (source: %#)", pObject->getName().c_str(),
                               reference._ownerName.empty() ? "self" : reference._ownerName.c_str(), reference._ownerID, reference._componentKey.c_str(), entry._sourceName.c_str() );
            pScene->keepUnresolvedAttach( reference );
        }
    }

    bool ClientOnlyTypeTable::isClientOnlyTypeSkipped( [[maybe_unused]] const string_view typeName )
    {
        if constexpr ( build::kWithServerCode == false )
        {
            return false; // 클라이언트는 그 형식을 지었다 — 모르면 진짜 모르는 형식이다
        }
        else
        {
            if ( ObjectStateSerializerInternal::isServerHost() == false )
                return false; // 클라이언트 호스트는 그 모듈을 올렸다 — 모르면 진짜 모르는 형식이다
            const unordered_set<string>& uniqueName = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<ClientOnlyTypeNames>();
            return ContainerUtil::contains( uniqueName, typeName );
        }
    }
} // namespace sw
