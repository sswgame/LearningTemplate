#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/PropertyShapeHandleViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskArgs.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/Undo/ObjectSnapshot.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewSubsystem.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditRequest.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 선언이 놓인 자리입니다. 깊이 0 선언이면 `_list` 가 비고, 구조체 시퀀스 원소의 선언이면 그 시퀀스와 원소 자리, 구조체 칸 하나의 선언이면 그 칸(자리 0)이다. */
        struct PropertyShapeOwner
        {
            hashed_string _list{};
            uint32        _index{ 0 };
        };

        struct PropertyShapeHandleViewModelInternal
        {
            /** @brief 모양 선의 알파입니다 — 선택 윤곽 색을 조금 눌러 메시 윤곽과 가른다. */
            static constexpr float32 kLineAlpha = 0.85f;
            /** @brief 모양 선의 굵기(픽셀)입니다. */
            static constexpr float32 kLineThickness = 1.5f;

            /** @brief 메타 `Shape=` 에서 여러 모양을 가르는 글자입니다(`Box|Cylinder`). */
            static constexpr string_view kTypeSeparator = "|";

            /**
             * @brief 모양 목록 @p listType 의 모양마다 같은 이름의 열거자가 열거 @p info 에 있으면 true 입니다. 고를 수 없는 모양을 막는다.
             * @details 적지 않은 열거자는 된다. 그 값을 고르면 이 프로퍼티를 그리지 않는다(강체 셰이프의 볼록 껍질 · 삼각 메시는 크기 손잡이가 없다).
             */
            static bool isEveryTypeEnumerator( const EnumInfo& info, const vector<PropertyShapeType>& listType )
            {
                return ContainerUtil::containsIf( listType, [&]( PropertyShapeType type )
                {
                    return ContainerUtil::containsIf( info._listEnumerator, [&]( const EnumInfo::EnumeratorInfo& enumerator )
                    { return EnumNameCache::tryParseEnum<PropertyShapeType>( enumerator._name.view() ) == type; } ) == false;
                } ) == false;
            }

            /** @brief 모양 @p type 의 표식 비트입니다(`PropertyShapeHandleSession::Info::_typeMask`). */
            static constexpr uint16 toTypeBit( PropertyShapeType type ) { return EnumUtil::bit<uint16>( type ); }

            /**
             * @brief 축 규칙 @p axes 로 틀 @p inoutFrame 의 축을 바꿉니다(원점 · 배율은 그대로).
             * @details 요: 로컬 X 를 수평면에 눕힌 방향이 X, 월드 위가 Y, Z 는 X 를 요 회전으로 돌린 짝이다 — Detour 상자의 요(`NavMeshObstacleComponent::computeBoxYaw`)와 같은 축이다.
             */
            static void applyAxes( PropertyShapeAxes axes, PropertyShapeFrame& inoutFrame )
            {
                if ( axes == PropertyShapeAxes::Local )
                    return;
                if ( axes == PropertyShapeAxes::World )
                {
                    inoutFrame._axisX = float3::UnitX;
                    inoutFrame._axisY = float3::UnitY;
                    inoutFrame._axisZ = float3::UnitZ;
                    return;
                }
                const float3 flatX = float3{ inoutFrame._axisX._x, 0.0f, inoutFrame._axisX._z }.normalizedOr( float3::UnitX, MathUtil::kEpsilon );
                inoutFrame._axisX  = flatX;
                inoutFrame._axisY  = float3::UnitY;
                inoutFrame._axisZ  = float3{ -flatX._z, 0.0f, flatX._x };
            }

            /**
             * @brief 규칙 @p rule 로 틀의 배율 @p scale 을 값 @p inoutValue 의 저장 → 월드 배율에 옮깁니다.
             * @details 물리 규칙은 `PhysicsComponent::computeShapeScale3D` · `computeShapeScale2D` 가 정한다(`makeScaledShape` 가 같은 값을 쓴다 — 캐릭터 컨트롤러가 캡슐을 그 함수로 짓는다).
             */
            static void applyScaleRule( PropertyShapeScaleRule rule, const float3& scale, PropertyShapeValue& inoutValue )
            {
                if ( rule == PropertyShapeScaleRule::None )
                    return;
                const PropertyShapeTypeInfo& info = PropertyShapeTypeInfo::find( inoutValue._type );
                if ( rule == PropertyShapeScaleRule::Transform )
                {
                    // 월드 행렬 그대로 — 쓰는 쪽이 로컬 공간에서 판정한다(지역 볼륨 `trySampleInWorld`). 구 · 원기둥은 축마다 다른 배율이 타원이 된다.
                    if ( info._applyTransformScale != nullptr )
                        info._applyTransformScale( scale, inoutValue );
                    return;
                }
                const PhysicsShapeScale shapeScale = rule == PropertyShapeScaleRule::Physics2D ? PhysicsComponent::computeShapeScale2D( scale ) : PhysicsComponent::computeShapeScale3D( scale );
                if ( info._applyPhysicsScale != nullptr )
                    info._applyPhysicsScale( shapeScale, inoutValue );
            }

            /** @brief 각 형식(`Radians`)의 정규 이름입니다. 원뿔의 반각이 이 형식이다. */
            static const hashed_string& getAngleTypeName()
            {
                static const hashed_string s_radians( "Radians" );
                return s_radians;
            }

            /** @brief 프로퍼티가 컨테이너 · 비트필드가 아닌 형식 @p typeName 이면 true 입니다. */
            static bool isPlainType( const PropertyInfo& prop, const hashed_string& typeName )
            {
                return prop._bIsContainer == SW_FALSE && prop._bIsBitField == SW_FALSE && prop._typeName == typeName;
            }

            /** @brief float32 하나이면 true 입니다(둘째 값 `ShapeRange=` 가 받는 형식). */
            static bool isNumberType( const PropertyInfo& prop )
            {
                static const hashed_string s_float32( "float32" );
                return isPlainType( prop, s_float32 );
            }
            /** @brief float2 이면 true 입니다(2D 셰이프의 반 크기 · 위치). */
            static bool isPlanarType( const PropertyInfo& prop )
            {
                static const hashed_string s_float2( "float2" );
                return isPlainType( prop, s_float2 );
            }
            /** @brief float3 이면 true 입니다. */
            static bool isSpatialType( const PropertyInfo& prop )
            {
                static const hashed_string s_float3( "float3" );
                return isPlainType( prop, s_float3 );
            }
            /** @brief 벡터 하나(float3 또는 float2)이면 true 입니다. */
            static bool isVectorType( const PropertyInfo& prop ) { return isSpatialType( prop ) || isPlanarType( prop ); }

            /** @brief 벡터 칸의 값입니다(float2 는 z 0). 다른 형식이면 0 이다. */
            static float3 getVectorValue( const PropertyInfo& prop, const void* pInstance )
            {
                if ( isPlanarType( prop ) )
                {
                    const float2* pPlanar = prop.getValuePointer<float2>( pInstance );
                    return pPlanar != nullptr ? float3::fromPlanar( *pPlanar ) : float3{};
                }
                const float3* pVector = isSpatialType( prop ) ? prop.getValuePointer<float3>( pInstance ) : nullptr;
                return pVector != nullptr ? *pVector : float3{};
            }

            /** @brief 숫자 칸의 값입니다 — float32 그대로, 벡터 칸이면 그 x 다. */
            static float32 getNumberValue( const PropertyInfo& prop, const void* pInstance )
            {
                if ( isVectorType( prop ) )
                    return getVectorValue( prop, pInstance )._x;
                const float32* pNumber = prop.getValuePointer<float32>( pInstance );
                return pNumber != nullptr ? *pNumber : 0.0f;
            }

            /** @brief 컴포넌트의 모양 틀입니다 — 씬 컴포넌트면 그것, 아니면 오브젝트의 주 씬 컴포넌트의 월드 위치 · 회전(배율 없이). 없으면 없음입니다. */
            static optional<PropertyShapeFrame> findFrame( const Component& component )
            {
                const SceneComponent* pScene = TypeCastUtil::isA<SceneComponent>( &component ) ? static_cast<const SceneComponent*>( &component ) : nullptr;
                if ( pScene == nullptr )
                    pScene = component.getOwner().getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return nullopt;
                const float4x4               world = pScene->getWorldMatrix();
                const float3                 axisX = float3::transformVector( float3::UnitX, world );
                const float3                 axisY = float3::transformVector( float3::UnitY, world );
                const float3                 axisZ = float3::transformVector( float3::UnitZ, world );
                optional<PropertyShapeFrame> frame{ std::in_place };
                frame->_origin = pScene->getWorldPosition();
                frame->_axisX  = axisX.normalizedOr( float3::UnitX, MathUtil::kEpsilon );
                frame->_axisY  = axisY.normalizedOr( float3::UnitY, MathUtil::kEpsilon );
                frame->_axisZ  = axisZ.normalizedOr( float3::UnitZ, MathUtil::kEpsilon );
                frame->_scale  = world.getAxisLengths(); // 그리기 · 손잡이 전용이라 축 길이 근사로 충분하다
                return frame;
            }

            /** @brief 선언을 든 칸 @p prop 의 형식입니다 — 구조체 시퀀스면 원소 형식, 구조체 칸 하나면 그 형식이다. 등록 형식이 아니면 nullptr 입니다. */
            static const TypeInfo* findOwnerType( const PropertyInfo& prop, const TypeRegistry& registry )
            {
                const bool bSequence = prop.findFlatSequence() != nullptr;
                return registry.findType( bSequence ? prop._container._elementTypeName : prop._typeName );
            }

            /** @brief 인스턴스 @p pInstance 의 선언 @p listDecl 마다 지금 그리는 모양이면 @p visit( 선언, 값, 자리 ) 를 부릅니다. */
            template <typename Visit>
            static void visitDeclarations( const vector<PropertyShapeHandleSession::Info>& listDecl, const void* pInstance, const PropertyShapeFrame& frame, const PropertyShapeOwner& owner, Visit& visit )
            {
                for ( const PropertyShapeHandleSession::Info& decl : listDecl )
                {
                    // 조건이 거짓인 프로퍼티(모양 열거가 다른 쪽을 고른 부피)는 인스펙터가 막는 것처럼 그리지도 끌지도 않는다.
                    if ( PropertyGridLayout::getEditState( *decl._pProperty, ObjectAddress{ pInstance } ) != PropertyEditState::Enabled )
                        continue;
                    if ( decl.findSelectedType( pInstance ).has_value() == false )
                        continue; // 고르는 열거가 열거자 밖 값이거나 이 프로퍼티에 적지 않은 모양이다

                    visit( decl, decl.makeValue( pInstance, frame ), owner );
                }
            }

            /**
             * @brief 인스턴스 @p pInstance(타입 @p type)의 선언형 모양마다 @p visit( 선언, 값, 자리 ) 를 부릅니다. 깊이 0 선언 다음에 구조체 시퀀스의 원소마다 원소 형식의 선언을 돈다.
             * @details 시퀀스 원소는 컴포넌트와 같은 틀 @p frame 을 받고, 원소 안의 자리는 그 형식의 선언(`ShapeCenter` · `ShapeRotation`)이 옮긴다.
             */
            template <typename Visit>
            static void forEachInstanceShape( const TypeInfo& type, const void* pInstance, const PropertyShapeFrame& frame, PropertyShapeHandleSession& session, Visit&& visit )
            {
                visitDeclarations( session.collectDeclarations( type ), pInstance, frame, PropertyShapeOwner{}, visit );

                for ( const PropertyShapeHandleSession::NestedField& field : session.collectNestedProperties( type ) )
                {
                    const PropertyInfo& prop = *field._pProperty;
                    if ( field._pSequence == nullptr )
                    {
                        // 구조체 칸 하나(볼륨 모양 `VolumeShape _volume`)는 그 칸 자리에서 형식의 선언을 돈다.
                        visitDeclarations( session.collectDeclarations( *field._pFieldType ), prop.getRawPointer( pInstance ), frame, PropertyShapeOwner{ prop._name, 0 }, visit );
                        continue;
                    }
                    const void* pList = prop.getRawPointer( pInstance );
                    if ( pList == nullptr )
                        continue;
                    const size_t count = field._pSequence->getSize( pList );
                    for ( size_t index = 0; index < count; ++index )
                    {
                        visitDeclarations( session.collectDeclarations( *field._pFieldType ), field._pSequence->getElementConst( pList, index ), frame, PropertyShapeOwner{ prop._name, static_cast<uint32>( index ) }, visit );
                    }
                }
            }

            /** @brief 오브젝트 @p object 의 선언형 모양마다 @p visit( 컴포넌트, 선언, 값, 자리 ) 를 부릅니다. */
            template <typename Visit>
            static void forEachShape( const GameObject& object, PropertyShapeHandleSession& session, Visit&& visit )
            {
                object.forEachComponent( [&]( Component* pComponent )
                {
                    const TypeInfo* pType = pComponent->getTypeInfo();
                    if ( pType == nullptr || pComponent->isActiveInHierarchy() == false )
                        return;
                    // 선택이 많으면 대부분은 모양 선언이 없는 타입이다. 틀(월드 행렬 분해)은 선언이 있을 때만 만든다.
                    if ( session.collectDeclarations( *pType ).empty() && session.collectNestedProperties( *pType ).empty() )
                        return;
                    const optional<PropertyShapeFrame> frame = findFrame( *pComponent );
                    if ( frame.has_value() == false )
                        return;
                    forEachInstanceShape( *pType, pComponent, *frame, session, [&]( const PropertyShapeHandleSession::Info& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
                    { visit( *pComponent, decl, value, owner ); } );
                } );
            }

            /** @brief 선언 @p decl 의 값 @p value 가 내는 손잡이를 @p outListHandle 뒤에 붙이고, 원소 선언이면 그 자리 @p owner 를 적습니다. */
            static void appendHandles( uint64 componentID, const PropertyShapeHandleSession::Info& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner, vector<PropertyShapeHandle>& outListHandle )
            {
                const size_t        first     = outListHandle.size();
                const hashed_string rangeName = decl._pRangeProperty != nullptr ? decl._pRangeProperty->_name : hashed_string{};
                value.collectHandles( componentID, decl._pProperty->_name, rangeName, outListHandle );
                for ( size_t index = first; index < outListHandle.size(); ++index )
                {
                    outListHandle[index]._listProperty = owner._list;
                    outListHandle[index]._listIndex    = owner._index;
                }
            }

            /** @brief 모양 @p type 의 값 꼴입니다. */
            static PropertyShapeValueType getValueType( PropertyShapeType type ) { return PropertyShapeTypeInfo::find( type )._valueType; }
            /** @brief float32 하나를 든 모양 종류(반지름 · 반각)이면 true 입니다. */
            static bool isNumberShapeType( PropertyShapeType type ) { return getValueType( type ) == PropertyShapeValueType::Number || getValueType( type ) == PropertyShapeValueType::Angle; }
            /** @brief 벡터 하나를 든 모양 종류이면 true 입니다. */
            static bool isVectorShapeType( PropertyShapeType type ) { return getValueType( type ) == PropertyShapeValueType::Vector; }
            /** @brief 점 목록 모양이면 true 입니다. */
            static bool isPointsShapeType( PropertyShapeType type ) { return getValueType( type ) == PropertyShapeValueType::PointList; }

            /** @brief 값 꼴마다 받는 프로퍼티 형식과 값 읽기입니다. */
            struct ValueOps
            {
                bool ( *_isAccepted )( const PropertyInfo& prop );
                void ( *_load )( const PropertyInfo& prop, const void* pInstance, PropertyShapeValue& outValue );

                /** @brief 값 꼴 하나의 구현입니다. 꼴을 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
                template <PropertyShapeValueType kType>
                struct Of;
            };
            /** @brief 모양 @p type 의 값 꼴이 받는 형식 · 읽는 법입니다. */
            static const ValueOps& getValueOps( PropertyShapeType type );

            /** @brief 메인 선택(하나)의 모양 값 가운데 @p pAccept 가 받는 종류의 첫 값입니다. 셸 · 선택 · 맞는 값이 없으면 비어 있습니다(감시 값 `Editor.PropertyShape*`). */
            static optional<PropertyShapeValue> findFirstShapeValue( bool ( *pAccept )( PropertyShapeType ) )
            {
                optional<PropertyShapeValue>          found;
                const EditorSelectionSubsystem* const pSelection = editor::EditorFocusUtil::findMainSceneSelection();
                const GameObject*                     pObject    = pSelection != nullptr ? pSelection->getPrimaryObject() : nullptr;
                SceneViewSubsystem* const             pSceneView = editor::EditorSubsystem::findSubsystem<SceneViewSubsystem>();
                if ( pObject == nullptr || pSceneView == nullptr )
                    return found;
                forEachShape( *pObject, pSceneView->getPropertyShapeSession(), [&]( const Component& /*component*/, const PropertyShapeHandleSession::Info& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
                {
                    if ( found.has_value() == false && pAccept( value._type ) )
                        found = value;
                } );
                return found;
            }

            /** @brief 감시 값 `Editor.PropertyShapeNumber` — 첫 float32 모양 값입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool tryGetFirstNumber( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const optional<PropertyShapeValue> value = findFirstShapeValue( &isNumberShapeType );
                outValue                                 = value.has_value() ? static_cast<float64>( value->_number ) : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.PropertyShapeVectorX` — 첫 float3 모양 값(상자 반 크기 · 원기둥 · 화살표)의 저장 x 입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool tryGetFirstVectorX( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const optional<PropertyShapeValue> value = findFirstShapeValue( &isVectorShapeType );
                outValue                                 = value.has_value() ? static_cast<float64>( value->_vector._x ) : 0.0;
                return true;
            }

            /** @brief 감시 값 `Editor.PropertyShapePointSum` — 첫 점 목록의 저장 값 성분 합입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool tryGetFirstPointSum( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const optional<PropertyShapeValue> value = findFirstShapeValue( &isPointsShapeType );
                outValue                                 = 0.0;
                if ( value.has_value() == false )
                    return true;
                for ( const float3& point : value->_listPoint )
                {
                    outValue += static_cast<float64>( point._x + point._y + point._z );
                }
                return true;
            }

            [[nodiscard]] static bool tryGetCommitCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                SceneViewSubsystem* const pSceneView = editor::EditorSubsystem::findSubsystem<SceneViewSubsystem>();
                if ( pSceneView == nullptr )
                    return false;
                outValue = static_cast<float64>( pSceneView->getPropertyShapeSession()._viewModel.getCommitCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetDrawnHandleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                SceneViewSubsystem* const pSceneView = editor::EditorSubsystem::findSubsystem<SceneViewSubsystem>();
                if ( pSceneView == nullptr )
                    return false;
                outValue = static_cast<float64>( pSceneView->getPropertyShapeSession()._drawnHandleCount );
                return true;
            }
        };

        template <>
        struct PropertyShapeHandleViewModelInternal::ValueOps::Of<PropertyShapeValueType::Number> : PropertyShapeHandleViewModelInternal
        {
            /** @brief 숫자 모양은 float32 또는 벡터 칸의 x 다. */
            static bool isAccepted( const PropertyInfo& prop ) { return isNumberType( prop ) || isVectorType( prop ); }

            static void load( const PropertyInfo& prop, const void* pInstance, PropertyShapeValue& outValue )
            {
                outValue._number = getNumberValue( prop, pInstance ); // 벡터 칸이면 그 x(지역 볼륨의 구 반지름)
            }
        };

        template <>
        struct PropertyShapeHandleViewModelInternal::ValueOps::Of<PropertyShapeValueType::Vector> : PropertyShapeHandleViewModelInternal
        {
            static bool isAccepted( const PropertyInfo& prop ) { return isVectorType( prop ); }

            static void load( const PropertyInfo& prop, const void* pInstance, PropertyShapeValue& outValue )
            {
                outValue._vector  = getVectorValue( prop, pInstance );
                outValue._bPlanar = isPlanarType( prop ) ? 1 : 0;
            }
        };

        template <>
        struct PropertyShapeHandleViewModelInternal::ValueOps::Of<PropertyShapeValueType::Angle> : PropertyShapeHandleViewModelInternal
        {
            static bool isAccepted( const PropertyInfo& prop ) { return isPlainType( prop, getAngleTypeName() ); }

            static void load( const PropertyInfo& prop, const void* pInstance, PropertyShapeValue& outValue )
            {
                const Radians* pAngle = prop.getValuePointer<Radians>( pInstance );
                outValue._number      = pAngle != nullptr ? pAngle->radians() : 0.0f;
            }
        };

        template <>
        struct PropertyShapeHandleViewModelInternal::ValueOps::Of<PropertyShapeValueType::PointList> : PropertyShapeHandleViewModelInternal
        {
            static bool isAccepted( const PropertyInfo& prop )
            {
                static const hashed_string s_float3List( "vector<float3>" );
                return prop._typeName == s_float3List;
            }

            static void load( const PropertyInfo& prop, const void* pInstance, PropertyShapeValue& outValue )
            {
                const vector<float3>* pListPoint = prop.getValuePointer<vector<float3>>( pInstance );
                if ( pListPoint != nullptr )
                    outValue._listPoint = *pListPoint;
            }
        };

        const PropertyShapeHandleViewModelInternal::ValueOps& PropertyShapeHandleViewModelInternal::getValueOps( PropertyShapeType type )
        {
            static constexpr auto kArrOps = EnumArray<PropertyShapeValueType, ValueOps>::makeEach( []( auto key )
            { return ValueOps{ &ValueOps::Of<decltype( key )::value>::isAccepted, &ValueOps::Of<decltype( key )::value>::load }; } );
            return kArrOps[getValueType( type )];
        }
    } // namespace

    expected<void> PropertyShapeHandleSession::Info::collect( const TypeInfo& type, vector<Info>& outListDecl )
    {
        using Internal = PropertyShapeHandleViewModelInternal;
        static const hashed_string s_shapeKey( "Shape" );
        static const hashed_string s_rangeKey( "ShapeRange" );
        static const hashed_string s_axesKey( "ShapeAxes" );
        static const hashed_string s_originKey( "ShapeOrigin" );
        static const hashed_string s_scaleKey( "ShapeScale" );
        static const hashed_string s_centerKey( "ShapeCenter" );
        static const hashed_string s_rotationKey( "ShapeRotation" );
        static const hashed_string s_selectorKey( "ShapeSelector" );
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            const string* pShape = prop.findCustomMeta( s_shapeKey );
            if ( pShape == nullptr )
                continue;
            // `Box|Cylinder` — 여럿이면 고르는 열거가 정한다.
            vector<PropertyShapeType> listType;
            for ( const string_view part : StringUtil::split( *pShape, Internal::kTypeSeparator ) )
            {
                const optional<PropertyShapeType> shapeType = EnumNameCache::tryParseEnum<PropertyShapeType>( StringUtil::trim( part ) );
                if ( shapeType.has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "unknown Shape (a PropertyShapeType enumerator name)", prop._name.view() } );
                if ( Internal::getValueOps( *shapeType )._isAccepted( prop ) == false )
                {
                    return unexpected( Error{ Error::Type::InvalidArgument,
                                              "Shape value type mismatch (Box/Arrow/Cylinder: float3 or float2, Cone: Radians, Points: vector<float3>, the others: float32 or the x of a float3/float2)",
                                              prop._name.view() } );
                }
                listType.push_back( *shapeType );
            }
            Info decl{};
            decl._pProperty = &prop;
            decl._type      = listType.front();
            for ( const PropertyShapeType shapeType : listType )
            {
                decl._typeMask = static_cast<uint16>( decl._typeMask | Internal::toTypeBit( shapeType ) );
            }
            const string* pSelector = prop.findCustomMeta( s_selectorKey );
            if ( pSelector != nullptr )
            {
                const PropertyInfo* pSelectorProp = type.findProperty( hashed_string{ pSelector->c_str() } );
                const EnumInfo*     pEnum         = pSelectorProp != nullptr ? editor::EditorSubsystem::getSubsystem<TypeRegistry>().findEnum( pSelectorProp->_typeName ) : nullptr;
                if ( pEnum == nullptr || Internal::isEveryTypeEnumerator( *pEnum, listType ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "ShapeSelector needs an enum property with an enumerator named after each listed shape", prop._name.view() } );
                decl._pSelectorProperty = pSelectorProp;
                decl._pSelectorEnum     = pEnum;
            }
            else if ( listType.size() > 1 )
            {
                return unexpected( Error{ Error::Type::InvalidArgument, "Shape=A|B needs ShapeSelector=<enum property>", prop._name.view() } );
            }
            const bool    bSelected = decl._pSelectorProperty != nullptr;
            const bool    bRange    = ContainerUtil::containsIf( listType, []( PropertyShapeType shapeType )
            { return PropertyShapeTypeInfo::find( shapeType )._bUsesRange; } );
            const string* pRange    = prop.findCustomMeta( s_rangeKey );
            if ( bRange )
            {
                const PropertyInfo* pRangeProp = pRange != nullptr ? type.findProperty( hashed_string{ pRange->c_str() } ) : nullptr;
                if ( pRangeProp == nullptr || Internal::isNumberType( *pRangeProp ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "Shape=Cone/Capsule/Rect needs ShapeRange=<float32 property of the same type>", prop._name.view() } );
                decl._pRangeProperty = pRangeProp;
            }
            else if ( pRange != nullptr )
            {
                return unexpected( Error{ Error::Type::InvalidArgument, "ShapeRange is only for Shape=Cone/Capsule/Rect", prop._name.view() } );
            }
            const string* pAxes = prop.findCustomMeta( s_axesKey );
            if ( pAxes != nullptr )
            {
                const optional<PropertyShapeAxes> axes = EnumNameCache::tryParseEnum<PropertyShapeAxes>( *pAxes );
                if ( axes.has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "ShapeAxes is Local, World or Yaw", prop._name.view() } );
                decl._axes = *axes;
            }
            const string* pOrigin = prop.findCustomMeta( s_originKey );
            if ( pOrigin != nullptr )
            {
                const bool bSingleCapsule = PropertyShapeTypeInfo::find( decl._type )._bAllowsBaseOrigin && bSelected == false;
                const bool bKnownOrigin   = *pOrigin == "Base" || *pOrigin == "Center";
                if ( bSingleCapsule == false || bKnownOrigin == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "ShapeOrigin is Base or Center, only for a single Shape=Capsule", prop._name.view() } );
                decl._bBaseOrigin = *pOrigin == "Base" ? 1 : 0;
            }
            const string* pCenter = prop.findCustomMeta( s_centerKey );
            if ( pCenter != nullptr )
            {
                const PropertyInfo* pCenterProp = type.findProperty( hashed_string{ pCenter->c_str() } );
                if ( pCenterProp == nullptr || Internal::isVectorType( *pCenterProp ) == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "ShapeCenter needs a float3 or float2 property of the same type", prop._name.view() } );
                decl._pCenterProperty = pCenterProp;
            }
            const string* pRotation = prop.findCustomMeta( s_rotationKey );
            if ( pRotation != nullptr )
            {
                const PropertyInfo* pRotationProp = type.findProperty( hashed_string{ pRotation->c_str() } );
                const bool          bAccepted     = pRotationProp != nullptr && ( Internal::isSpatialType( *pRotationProp ) || Internal::isPlainType( *pRotationProp, Internal::getAngleTypeName() ) );
                if ( bAccepted == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "ShapeRotation needs a float3 (Euler angles in radians) or Radians (turn about local Z) property of the same type", prop._name.view() } );
                decl._pRotationProperty = pRotationProp;
            }
            const string* pScale = prop.findCustomMeta( s_scaleKey );
            if ( pScale != nullptr )
            {
                const optional<PropertyShapeScaleRule> rule      = EnumNameCache::tryParseEnum<PropertyShapeScaleRule>( *pScale );
                const bool                             bScalable = ContainerUtil::containsIf( listType, []( PropertyShapeType shapeType )
                { return PropertyShapeTypeInfo::find( shapeType )._bAcceptsScale == false; } ) == false;
                const bool                             bPoints   = ContainerUtil::containsIf( listType, &Internal::isPointsShapeType );
                // 월드 행렬 그대로(Transform)는 축마다 배율을 받을 수 있는 모양만이다 — 원 · 캡슐은 쓰는 쪽(물리)이 한 배율만 먹인다.
                const bool bPerAxisScale = ContainerUtil::containsIf( listType, []( PropertyShapeType shapeType )
                { return PropertyShapeTypeInfo::find( shapeType )._applyTransformScale == nullptr; } ) == false;
                const bool bFits         = rule.has_value() &&
                                           ( *rule == PropertyShapeScaleRule::None || ( *rule == PropertyShapeScaleRule::Transform ? bPerAxisScale : bPoints == false ) );
                if ( bFits == false || bScalable == false )
                {
                    return unexpected( Error{ Error::Type::InvalidArgument,
                                              "ShapeScale is None, Physics, Physics2D or Transform, not for Shape=Cone/Arrow; Transform is for Points/Box/Sphere/Cylinder, Points takes None or Transform",
                                              prop._name.view() } );
                }
                decl._scaleRule = *rule;
            }
            outListDecl.push_back( decl );
        }
        return {};
    }

    optional<PropertyShapeType> PropertyShapeHandleSession::Info::findSelectedType( const void* pInstance ) const
    {
        if ( _pSelectorProperty == nullptr )
            return _type;
        const void* pValue = _pSelectorProperty->getRawPointer( pInstance );
        if ( pValue == nullptr )
            return nullopt;
        const hashed_string         name = _pSelectorEnum->getNameByValue( _pSelectorEnum->readValueFromMemory( pValue ) );
        optional<PropertyShapeType> type = EnumNameCache::tryParseEnum<PropertyShapeType>( name.view() );
        if ( type.has_value() == false || ( _typeMask & PropertyShapeHandleViewModelInternal::toTypeBit( *type ) ) == 0 )
            return nullopt;
        return type;
    }

    PropertyShapeValue PropertyShapeHandleSession::Info::makeValue( const void* pInstance, const PropertyShapeFrame& frame ) const
    {
        PropertyShapeValue value{};
        value._frame       = frame;
        value._type        = findSelectedType( pInstance ).value_or( _type ); // 열거자 밖 값은 부르는 쪽(`forEachShape`)이 미리 거른다
        value._bBaseOrigin = _bBaseOrigin;
        using Internal     = PropertyShapeHandleViewModelInternal;
        if ( _pCenterProperty != nullptr )
        {
            // 쓰는 쪽은 `float3::transform( _center, world )` 다 — 축(회전) × 배율 크기가 행렬의 행이라 같은 점이다. float2(2D 셰이프)는 z 0 이다.
            const float3 center  = Internal::getVectorValue( *_pCenterProperty, pInstance );
            value._frame._origin = frame._origin + frame.toWorldVector( float3::multiply( center, frame._scale ) );
        }
        if ( _pRotationProperty != nullptr )
        {
            // 셰이프의 바디 기준 회전이다. 바디 회전 안에서 돌린다(강체가 셰이프를 놓는 `bodyRotation * makeFromYawPitchRoll( _localRotation )` 과 같다).
            // Radians 는 로컬 XY 평면의 한 각이다(2D 셰이프 `_localAngle`). Box2D `b2MakeRot` 와 같이 X 에서 Y 쪽으로 돈다.
            if ( Internal::isPlainType( *_pRotationProperty, Internal::getAngleTypeName() ) )
            {
                const Radians* pAngle = _pRotationProperty->getValuePointer<Radians>( pInstance );
                const float32  angle  = pAngle != nullptr ? pAngle->radians() : 0.0f;
                const float32  cosine = MathUtil::cos( angle );
                const float32  sine   = MathUtil::sin( angle );
                value._frame._axisX   = frame.toWorldVector( float3{ cosine, sine, 0.0f } );
                value._frame._axisY   = frame.toWorldVector( float3{ -sine, cosine, 0.0f } );
            }
            else
            {
                const float3*    pEuler = _pRotationProperty->getValuePointer<float3>( pInstance );
                const quaternion local  = pEuler != nullptr ? quaternion::makeFromYawPitchRoll( *pEuler ) : quaternion::Identity;
                value._frame._axisX     = frame.toWorldVector( local.getRightVector() );
                value._frame._axisY     = frame.toWorldVector( local.getUpVector() );
                value._frame._axisZ     = frame.toWorldVector( local.getForwardVector() );
            }
        }
        Internal::applyAxes( _axes, value._frame );
        Internal::getValueOps( value._type )._load( *_pProperty, pInstance, value );
        if ( _pRangeProperty != nullptr )
            value._range = Internal::getNumberValue( *_pRangeProperty, pInstance );
        Internal::applyScaleRule( _scaleRule, frame._scale, value );
        return value;
    }

    PropertyShapeHandleViewModel::PropertyShapeHandleViewModel()
        : _pBefore{}
        , _undoLabel{}
        , _object{}
        , _commitCount{ 0 }
        , _bChanged{ 0 }
    {
    }

    PropertyShapeHandleViewModel::~PropertyShapeHandleViewModel() = default;

    void PropertyShapeHandleViewModel::gather( PropertyShapeHandleSession& session, GameObjectHandle dragged, ViewState& outState )
    {
        outState._object = GameObjectHandle{};
        outState._listHandle.clear();
        GameObject* pObject = nullptr;
        if ( dragged.isValid() )
            pObject = editor::EditorSceneUtil::findGameObject( dragged );
        else if ( editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjectCount() == 1 )
            pObject = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
        const bool bLive = pObject != nullptr && pObject->isPendingDestroy() == false;
        if ( bLive == false || EditorPlaySessionSubsystem::getLiveState().allowsSceneEdits() == false )
            return;
        PropertyShapeHandleViewModelInternal::forEachShape( *pObject, session,
                                                            [&]( const Component& component, const PropertyShapeHandleSession::Info& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
        { PropertyShapeHandleViewModelInternal::appendHandles( component.getComponentID(), decl, value, owner, outState._listHandle ); } );
        outState._object = pObject->getHandle();
    }

    bool PropertyShapeHandleViewModel::applyDragTo( MutableObjectAddress root, const TypeInfo& type, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry )
    {
        // 값을 읽는 자리(`pTarget` · `pTargetType`)는 원소 필드면 그 원소다. 쓰기는 늘 뿌리에서 경로로 한다(인스펙터와 같은 길).
        void*               pTarget     = root.get();
        const TypeInfo*     pTargetType = &type;
        PropertyEditRequest request{};
        request._path._root = handle.getRootProperty();
        if ( handle._listProperty.empty() == false )
        {
            const PropertyInfo*              pListProp = type.findProperty( handle._listProperty );
            const ISequenceContainerWrapper* pSequence = pListProp != nullptr ? pListProp->findFlatSequence() : nullptr;
            if ( pListProp == nullptr )
                return false;
            if ( pSequence != nullptr )
            {
                void* pList = pListProp->getRawPointer( root.get() );
                if ( pList == nullptr || handle._listIndex >= pSequence->getSize( pList ) )
                    return false; // 끄는 사이 원소가 사라졌다
                pTarget = pSequence->getElement( pList, handle._listIndex );
                request._path._listNode.push_back( PropertyEditPath::Node{ hashed_string{}, handle._listIndex, PropertyPathStep::Element } );
            }
            else
            {
                pTarget = pListProp->getRawPointer( root.get() ); // 구조체 칸 하나
            }
            pTargetType = PropertyShapeHandleViewModelInternal::findOwnerType( *pListProp, registry );
            if ( pTarget == nullptr || pTargetType == nullptr )
                return false;
            request._path._listNode.push_back( PropertyEditPath::Node{ handle._property, 0, PropertyPathStep::Field } );
        }
        const PropertyInfo* pProp = pTargetType->findProperty( handle._property );
        if ( pProp == nullptr )
            return false;
        using Internal = PropertyShapeHandleViewModelInternal;
        // 벡터 칸 쓰기 — float2(2D 셰이프)는 z 를 버리고 그 형식으로 넘긴다. 같은 값이면 쓰지 않는다.
        const auto writeVector = [&]( const float3& next ) -> bool
        {
            const float3 before = Internal::getVectorValue( *pProp, pTarget );
            if ( before == next )
                return false;
            request._type  = PropertyEditType::SetValue;
            request._value = Internal::isPlanarType( *pProp ) ? TaskValue{
                                                                    float2{ next._x, next._y }
            }
                                                              : TaskValue{ next };
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && Internal::getVectorValue( *pProp, pTarget ) != before;
        };
        if ( handle.isVectorValue() )
            return writeVector( handle.computeDraggedVector( ray ) );
        if ( handle._type != PropertyShapeHandleType::Point && Internal::isVectorType( *pProp ) )
        {
            // 숫자 모양을 벡터 칸에 단 것이다(지역 볼륨의 구 반지름 = `_halfExtents.x`) — x 만 바꾸고 나머지 축은 지킨다.
            float3 next = Internal::getVectorValue( *pProp, pTarget );
            next._x     = handle.computeDraggedNumber( ray );
            return writeVector( next );
        }
        if ( handle._type == PropertyShapeHandleType::Point )
        {
            const vector<float3>* pListPoint   = pProp->getValuePointer<vector<float3>>( pTarget );
            const float3          dragged      = handle.computeDraggedVector( ray );
            const bool            bPointExists = pListPoint != nullptr && handle._elementIndex < pListPoint->size();
            if ( bPointExists == false || ( *pListPoint )[handle._elementIndex] == dragged )
                return false; // 끄는 사이 점이 사라졌다
            request._type  = PropertyEditType::SetValue;
            request._value = TaskValue{ dragged };
            request._path._listNode.push_back( PropertyEditPath::Node{ hashed_string{}, handle._elementIndex, PropertyPathStep::Element } );
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied;
        }
        if ( pProp->_typeName == Internal::getAngleTypeName() )
        {
            const Radians* pCurrent = pProp->getValuePointer<Radians>( pTarget );
            if ( pCurrent == nullptr )
                return false;
            const Radians before = *pCurrent;
            request._type        = PropertyEditType::SetNumber; // 각의 숫자는 도다(`PackedValueTraits<Radians>`) — 끈 라디안을 도로 넘겨 범위도 도로 자른다
            request._number      = static_cast<float64>( handle.computeDraggedNumber( ray ) ) * Radians::kDegreesPerRadian;
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && *pProp->getValuePointer<Radians>( pTarget ) != before;
        }
        const float32* pCurrent = pProp->getValuePointer<float32>( pTarget );
        if ( pCurrent == nullptr )
            return false;
        const float32 before = *pCurrent;
        request._type        = PropertyEditType::SetNumber; // 허용 범위(`Min` · `Max`)로 자른다 — 인스펙터 칸과 같은 길
        request._number      = static_cast<float64>( handle.computeDraggedNumber( ray ) );
        return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && *pProp->getValuePointer<float32>( pTarget ) != before;
    }

    bool PropertyShapeHandleViewModel::applyDrag( Component& component, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry )
    {
        const TypeInfo* pType = component.getTypeInfo();
        if ( pType == nullptr || applyDragTo( MutableObjectAddress{ &component }, *pType, handle, ray, registry ) == false )
            return false;
        PropertyEditTarget::notifyEdited( component.getOwner(), &component, PropertyName::fromData( handle.getRootProperty() ) ); // 인스펙터의 쓰기 길과 같은 알림
        return true;
    }

    void PropertyShapeHandleViewModel::apply( const vector<PropertyShapeHandleCommand>& listCommand )
    {
        for ( const PropertyShapeHandleCommand& command : listCommand )
        {
            EditorDragCommandUtil::dispatch(
                command._type, [&]
            { capture( command ); },
                [&]
            { drag( command ); },
                [&]
            { end( command._bCommit ); } );
        }
    }

    void PropertyShapeHandleViewModel::capture( const PropertyShapeHandleCommand& command )
    {
        GameObject*         pObject    = editor::EditorSceneUtil::findGameObject( command._object );
        const Component*    pComponent = pObject != nullptr ? pObject->findComponentByID( command._handle._componentID ) : nullptr;
        const TypeInfo*     pType      = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
        const bool          bElement   = command._handle._listProperty.empty() == false;
        const PropertyInfo* pListProp  = pType != nullptr && bElement ? pType->findProperty( command._handle._listProperty ) : nullptr;
        const TypeInfo*     pOwnerType = bElement ? ( pListProp != nullptr ? PropertyShapeHandleViewModelInternal::findOwnerType( *pListProp, editor::EditorSubsystem::getSubsystem<TypeRegistry>() ) : nullptr ) : pType;
        const PropertyInfo* pProp      = pOwnerType != nullptr ? pOwnerType->findProperty( command._handle._property ) : nullptr;
        const string        display    = pProp != nullptr ? pProp->_metadata->getEditor()._displayName : string{};
        _object                        = command._object;
        _pBefore                       = pObject != nullptr ? make_unique<expected<ObjectSnapshot>>( EditorTransaction::captureSnapshot( pObject ) ) : unique_ptr<expected<ObjectSnapshot>>{};
        _undoLabel                     = "Edit ";
        _undoLabel += display.empty() ? string{ command._handle._property.view() } : display;
        _bChanged = 0;
    }

    void PropertyShapeHandleViewModel::drag( const PropertyShapeHandleCommand& command )
    {
        GameObject* pObject    = editor::EditorSceneUtil::findGameObject( command._object );
        Component*  pComponent = pObject != nullptr ? pObject->findComponentByID( command._handle._componentID ) : nullptr;
        if ( pComponent != nullptr && applyDrag( *pComponent, command._handle, command._ray, editor::EditorSubsystem::getSubsystem<TypeRegistry>() ) )
            _bChanged = 1;
    }

    PropertyShapeDragResult PropertyShapeHandleViewModel::computeDragResult( bool bCommit, bool bChanged, bool bSnapshot, EditorSceneEditRoute route, bool bObjectAlive )
    {
        if ( bChanged == false || bObjectAlive == false )
            return PropertyShapeDragResult::None;
        return bCommit && bSnapshot && route == EditorSceneEditRoute::Record ? PropertyShapeDragResult::Record : PropertyShapeDragResult::Lost;
    }

    void PropertyShapeHandleViewModel::end( bool bCommit )
    {
        GameObject* const pObject  = editor::EditorSceneUtil::findGameObject( _object );
        const bool        bChanged = _bChanged != 0 && pObject != nullptr;
        // 바뀐 끌기만 길을 묻는다. 거절 이유 로그(`Editor.SceneEditRefused`)는 잃을 편집이 있을 때만 남긴다.
        const EditorSceneEditRoute    route  = bChanged ? EditorPlaySessionSubsystem::routeSceneEdit( _undoLabel.c_str() ) : EditorSceneEditRoute::Refused;
        const PropertyShapeDragResult action = computeDragResult( bCommit, _bChanged != 0, _pBefore != nullptr && _pBefore->has_value(), route, pObject != nullptr );
        if ( action == PropertyShapeDragResult::Record )
        {
            EditorTransaction transaction;
            EditorSceneCommands::commitModify( transaction, pObject, *_pBefore, _undoLabel );
            ++_commitCount;
        }
        else if ( action == PropertyShapeDragResult::Lost )
        {
            // 값은 `applyDrag` 로 이미 바뀌었다. 기록 없이 조용히 넘기면 Ctrl+Z 로 돌릴 수 없는 편집이 남는다.
            SW_LOG_ERROR_ID( "PropertyShape.DragNotRecorded", "'%#' was changed by a shape handle drag but no undo step was recorded (%#)", pObject->getName().c_str(),
                             route != EditorSceneEditRoute::Record ? EditorPlaySessionSubsystem::describeUnrecordedRoute( route )
                                                                   : ( bCommit ? "the snapshot before the drag is empty" : "the handle went away" ) );
        }
        _object = GameObjectHandle{};
        _pBefore.reset();
        _bChanged = 0;
    }

    const vector<PropertyShapeHandleSession::Info>& PropertyShapeHandleSession::collectDeclarations( const TypeInfo& type )
    {
        // 선택한 오브젝트 · 컴포넌트마다 프레임마다 부른다 — 메타 글을 다시 풀지 않게 타입마다 모아 둔다. 핫 리로드가 타입을 바꾸면 세대가 올라 비운다.
        // 알린 타입 목록도 주소가 열쇠라 함께 비운다. 다시 읽은 타입이 옛 주소에 놓여도 틀린 선언을 다시 알린다.
        const uint32 generation = TypeRegistry::getGeneration();
        if ( generation != _declarationGeneration )
        {
            _mapDeclaration.clear();
            _mapNestedField.clear();
            _listReportedType.clear();
            _declarationGeneration = generation;
        }
        const auto cached = _mapDeclaration.find( &type );
        if ( cached != _mapDeclaration.end() )
            return cached->second; // 프레임마다 부르므로 사본 없이 돌려준다. 다음 collectDeclarations 호출 전까지만 쓴다(삽입이 표를 옮길 수 있다)

        vector<Info>         listDecl;
        const expected<void> result = Info::collect( type, listDecl );
        if ( result.has_value() )
        {
            vector<Info>& listStored = _mapDeclaration[&type];
            listStored               = std::move( listDecl );
            return listStored;
        }
        vector<Info>& listStored = _mapDeclaration[&type]; // 틀린 선언은 빈 목록으로 둔다. 오류는 한 번만 알린다
        listStored.clear();
        if ( VectorUtil::addUnique( _listReportedType, &type ) )
            SW_LOG_ERROR_ID( "PropertyShape.InvalidDeclaration", "%#: %# - no shape is drawn for this type", type._fullyQualifiedName.c_str(), result.error() );
        return listStored;
    }

    const vector<PropertyShapeHandleSession::NestedField>& PropertyShapeHandleSession::collectNestedProperties( const TypeInfo& type )
    {
        // 인스턴스마다 프레임마다 부른다(선택 수 × 컴포넌트 수 × 칸 수) — 칸마다 형식 표를 찾는 일을 타입마다 한 번으로 한다.
        // 선언 표가 세대 바뀜으로 비워졌을 수 있어 먼저 `collectDeclarations` 로 세대를 맞춘다(그 표 안을 가리키는 목록이라 함께 비워야 한다).
        if ( _declarationGeneration != TypeRegistry::getGeneration() )
            (void)collectDeclarations( type );
        const auto cached = _mapNestedField.find( &type );
        if ( cached != _mapNestedField.end() )
            return cached->second;

        vector<NestedField> listNestedProperty;
        const TypeRegistry& registry = editor::EditorSubsystem::getSubsystem<TypeRegistry>();
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            const ISequenceContainerWrapper* pSequence = prop.findFlatSequence();
            if ( pSequence == nullptr && prop._bIsContainer != SW_FALSE )
                continue; // 평평한 시퀀스가 아닌 컨테이너(맵 · 집합)는 선언을 들지 않는다
            // 내장 형식(float3 · 이름)은 등록 형식이 아니거나 선언이 없다.
            const TypeInfo* pFieldType = registry.findType( pSequence != nullptr ? prop._container._elementTypeName : prop._typeName );
            if ( pFieldType == nullptr )
                continue;
            if ( collectDeclarations( *pFieldType ).empty() == false )
                listNestedProperty.push_back( NestedField{ &prop, pSequence, pFieldType } );
        }
        return _mapNestedField[&type] = std::move( listNestedProperty );
    }

    const vector<GameObjectHandle>& PropertyShapeHandleSession::collectShapeOwners( const GameObjectManager& manager, const vector<GameObjectHandle>& listHandle, uint64 selectionRevision )
    {
        // 구조 세대는 매니저끼리 겹치지 않아 씬이 바뀌어도 다시 모은다(`GameObjectManager::getStructureGeneration`).
        const uint64 digest = Hasher{}.add( selectionRevision ).add( manager.getStructureGeneration() ).add( TypeRegistry::getGeneration() ).finish();
        if ( digest == _shapeOwnerDigest )
            return _listShapeOwner;
        _shapeOwnerDigest = digest;
        _listShapeOwner.clear();
        const size_t count = MathUtil::min<size_t>( listHandle.size(), EditorVisualizerDrawList::kMaxDrawnSelectionCount );
        for ( size_t handleIndex = 0; handleIndex < count; ++handleIndex )
        {
            const GameObject* pObject = manager.resolveGameObject( listHandle[handleIndex] );
            if ( pObject == nullptr )
                continue;
            bool bHasShape = false;
            pObject->forEachComponent( [&]( Component* pComponent )
            {
                const TypeInfo* pType = pComponent->getTypeInfo();
                if ( pType == nullptr || bHasShape )
                    return;
                bHasShape = collectDeclarations( *pType ).empty() == false || collectNestedProperties( *pType ).empty() == false;
            } );
            if ( bHasShape )
                _listShapeOwner.push_back( listHandle[handleIndex] );
        }
        return _listShapeOwner;
    }

    void PropertyShapeHandleSession::collectInstanceHandles( const TypeInfo& type, const void* pInstance, const PropertyShapeFrame& frame, uint64 componentID,
                                                             vector<PropertyShapeHandle>& outListHandle )
    {
        PropertyShapeHandleViewModelInternal::forEachInstanceShape( type, pInstance, frame, *this, [&]( const Info& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
        { PropertyShapeHandleViewModelInternal::appendHandles( componentID, decl, value, owner, outListHandle ); } );
    }

    void PropertyShapeGatherer::gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
    {
        if ( args._pObjectManager == nullptr )
            return;
        EditorVisualizerLine prototype{};
        prototype._thickness                      = PropertyShapeHandleViewModelInternal::kLineThickness;
        prototype._colorRole                      = EditorVisualizerColorRole::SelectionOutline; // 선택한 오브젝트의 값이다 — 강조색은 선택에만(에디터 화면 규칙)
        prototype._color._w                       = PropertyShapeHandleViewModelInternal::kLineAlpha;
        PropertyShapeHandleSession&     session   = editor::EditorSubsystem::getSubsystem<SceneViewSubsystem>().getPropertyShapeSession();
        const EditorSelectionSubsystem& selection = editor::EditorFocusUtil::getMainSceneSelection();
        for ( const GameObjectHandle handle : session.collectShapeOwners( *args._pObjectManager, selection.getSelectedHandles(), selection.getRevision() ) )
        {
            const GameObject* pObject = args._pObjectManager->resolveGameObject( handle );
            const bool        bActive = pObject != nullptr && pObject->isPendingDestroy() == false && pObject->isActiveInHierarchy();
            if ( bActive == false )
                continue;
            PropertyShapeHandleViewModelInternal::forEachShape( *pObject, session,
                                                                [&]( const Component& /*component*/, const PropertyShapeHandleSession::Info& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
            { value.addLines( prototype, outDrawList ); } );
        }
    }

    SW_AUTOMATION_WATCH( editorPropertyShapeCommitCount, "Editor.PropertyShapeCommitCount", "Declared property shape handle drags that finished and left an undo entry",
                         &PropertyShapeHandleViewModelInternal::tryGetCommitCount, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeHandleCount, "Editor.PropertyShapeHandleCount", "Declared property shape handles drawn in the last frame",
                         &PropertyShapeHandleViewModelInternal::tryGetDrawnHandleCount, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeNumber, "Editor.PropertyShapeNumber", "First float32 declared shape value (radius, half angle) of the single selected object (0 when none)",
                         &PropertyShapeHandleViewModelInternal::tryGetFirstNumber, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeVectorX, "Editor.PropertyShapeVectorX", "Stored x of the first float3 declared shape value (box half size, cylinder radius) of the single selected object (0 when none)",
                         &PropertyShapeHandleViewModelInternal::tryGetFirstVectorX, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapePointSum, "Editor.PropertyShapePointSum", "Sum of the stored components of the first declared point list of the single selected object (0 when none)",
                         &PropertyShapeHandleViewModelInternal::tryGetFirstPointSum, Simulation );
} // namespace sw::editor
