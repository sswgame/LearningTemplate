#include "pch.h"

#include "Editor/Panels/Scene/Model/PropertyShapeViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskArgs.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyEditConditionExpr.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyEditRequest.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/Undo/ObjectSnapshot.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/Serialization/ObjectValidation.h"

#include "Foundation/Reflection/EnumInfo.h"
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

        struct PropertyShapeViewModelInternal
        {
            /** @brief 모양 선의 알파입니다 — 선택 윤곽 색을 조금 눌러 메시 윤곽과 가른다. */
            static constexpr float32 kLineAlpha = 0.85f;
            /** @brief 모양 선의 굵기(픽셀)입니다. */
            static constexpr float32 kLineThickness = 1.5f;

            /** @brief 메타 `Shape=` 의 글을 모양으로 바꿉니다. 모르는 글은 없음입니다. */
            static optional<PropertyShapeKind> findKind( const string& text )
            {
                if ( text == "Sphere" )
                    return PropertyShapeKind::Sphere;
                if ( text == "Box" )
                    return PropertyShapeKind::Box;
                if ( text == "Cone" )
                    return PropertyShapeKind::Cone;
                if ( text == "Arrow" )
                    return PropertyShapeKind::Arrow;
                if ( text == "Circle" )
                    return PropertyShapeKind::Circle;
                if ( text == "Capsule" )
                    return PropertyShapeKind::Capsule;
                if ( text == "Cylinder" )
                    return PropertyShapeKind::Cylinder;
                if ( text == "Points" )
                    return PropertyShapeKind::Points;
                if ( text == "Rect" )
                    return PropertyShapeKind::Rect;
                return nullopt;
            }

            /** @brief 메타 `Shape=` 에서 여러 모양을 가르는 글자입니다(`Box|Cylinder`). */
            static constexpr string_view kKindSeparator = "|";

            /** @brief 메타 `ShapeAxes=` 의 글을 축 규칙으로 바꿉니다. 모르는 글은 없음입니다. */
            static optional<PropertyShapeAxes> findAxes( const string& text )
            {
                if ( text == "Local" )
                    return PropertyShapeAxes::Local;
                if ( text == "World" )
                    return PropertyShapeAxes::World;
                if ( text == "Yaw" )
                    return PropertyShapeAxes::Yaw;
                return nullopt;
            }

            /**
             * @brief 모양 목록 @p listKind 의 모양마다 같은 이름의 열거자가 열거 @p info 에 있으면 true 입니다. 고를 수 없는 모양을 막는다.
             * @details 적지 않은 열거자는 된다. 그 값을 고르면 이 프로퍼티를 그리지 않는다(강체 셰이프의 볼록 껍질 · 삼각 메시는 크기 손잡이가 없다).
             */
            static bool isEveryKindEnumerator( const EnumInfo& info, const vector<PropertyShapeKind>& listKind )
            {
                return VectorUtil::containsIf( listKind, [&]( PropertyShapeKind kind )
                {
                    return VectorUtil::containsIf( info._listEnumerator, [&]( const EnumeratorInfo& enumerator )
                    { return findKind( string( enumerator._name.c_str() ) ) == kind; } ) == false;
                } ) == false;
            }

            /** @brief 모양 @p kind 의 표식 비트입니다(`PropertyShapeDecl::_kindMask`). */
            static constexpr uint16 toKindBit( PropertyShapeKind kind ) { return EnumUtil::bit<uint16>( kind ); }

            /** @brief 모양 @p kind 가 둘째 값(`ShapeRange=` — 원뿔 길이 · 캡슐 반 높이)을 쓰면 true 입니다. */
            static constexpr bool usesRange( PropertyShapeKind kind ) { return kind == PropertyShapeKind::Cone || kind == PropertyShapeKind::Capsule || kind == PropertyShapeKind::Rect; }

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
                const float3 flatX = float3{ inoutFrame._axisX._x, 0.0f, inoutFrame._axisX._z }.normalizeOr( float3::UnitX, MathUtil::kEpsilon );
                inoutFrame._axisX  = flatX;
                inoutFrame._axisY  = float3::UnitY;
                inoutFrame._axisZ  = float3{ -flatX._z, 0.0f, flatX._x };
            }

            /** @brief 메타 `ShapeScale=` 의 글을 규칙으로 바꿉니다. 모르는 글은 없음입니다. */
            static optional<PropertyShapeScaleRule> findScaleRule( const string& text )
            {
                if ( text == "None" )
                    return PropertyShapeScaleRule::None;
                if ( text == "Physics" )
                    return PropertyShapeScaleRule::Physics;
                if ( text == "Physics2D" )
                    return PropertyShapeScaleRule::Physics2D;
                if ( text == "Transform" )
                    return PropertyShapeScaleRule::Transform;
                return nullopt;
            }

            /**
             * @brief 규칙 @p rule 로 틀의 배율 @p scale 을 값 @p inoutValue 의 저장 → 월드 배율에 옮깁니다.
             * @details `PhysicsComponent::makeScaledShape`(3D · 2D)와 같은 식이다 — 캐릭터 컨트롤러가 캡슐을 그 함수로 짓는다. 그 함수의 규칙을 바꾸면 여기도 함께 바꾼다.
             */
            static void applyScaleRule( PropertyShapeScaleRule rule, const float3& scale, PropertyShapeValue& inoutValue )
            {
                if ( rule == PropertyShapeScaleRule::None )
                    return;
                if ( rule == PropertyShapeScaleRule::Transform )
                {
                    // 월드 행렬 그대로 — 쓰는 쪽이 로컬 공간에서 판정한다(지역 볼륨 `sampleInWorld`). 구 · 원기둥은 축마다 다른 배율이 타원이 된다.
                    if ( inoutValue._kind == PropertyShapeKind::Sphere )
                    {
                        inoutValue._axisScale = scale;
                    }
                    else if ( inoutValue._kind == PropertyShapeKind::Cylinder )
                    {
                        inoutValue._vectorScale = float3{ 1.0f, scale._y, 1.0f };
                        inoutValue._axisScale   = float3{ scale._x, 1.0f, scale._z };
                    }
                    else
                    {
                        inoutValue._vectorScale = scale; // 점 목록 · 상자
                    }
                    return;
                }
                const bool bPhysics2D = rule == PropertyShapeScaleRule::Physics2D;
                switch ( inoutValue._kind )
                {
                    case PropertyShapeKind::Box:
                    {
                        inoutValue._vectorScale = float3{ scale._x, scale._y, bPhysics2D ? 1.0f : scale._z };
                        break;
                    }
                    case PropertyShapeKind::Sphere:
                    {
                        inoutValue._numberScale = bPhysics2D ? MathUtil::max( scale._x, scale._y ) : MathUtil::max( MathUtil::max( scale._x, scale._z ), scale._y );
                        break;
                    }
                    case PropertyShapeKind::Circle:
                    {
                        inoutValue._numberScale = bPhysics2D ? MathUtil::max( scale._x, scale._y ) : MathUtil::max( scale._x, scale._z );
                        break;
                    }
                    case PropertyShapeKind::Capsule:
                    {
                        inoutValue._numberScale = bPhysics2D ? scale._x : MathUtil::max( scale._x, scale._z );
                        inoutValue._rangeScale  = scale._y;
                        break;
                    }
                    case PropertyShapeKind::Cylinder: // 반지름(x)은 캡슐처럼 max(X, Z), 반 높이(y)는 Y — 내비 장애물의 원기둥 식과 같다
                    {
                        inoutValue._vectorScale = float3{ bPhysics2D ? scale._x : MathUtil::max( scale._x, scale._z ), scale._y, 1.0f };
                        break;
                    }
                    case PropertyShapeKind::Cone:
                    case PropertyShapeKind::Arrow:
                    case PropertyShapeKind::Points:
                    case PropertyShapeKind::Rect: // 면광원 크기는 배율을 먹지 않는다(스폿 반경과 같다)
                    {
                        break;
                    }
                }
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

            /**
             * @brief 모양 @p kind 가 받는 값 형식이면 true 입니다.
             * @details 상자 · 화살표 · 원기둥은 벡터(float3 · float2), 원뿔은 Radians, 점 목록은 vector<float3>, 숫자 모양(구 · 원 · 캡슐)은 float32 또는 벡터 칸의 x 다.
             */
            static bool isValueTypeAccepted( PropertyShapeKind kind, const PropertyInfo& prop )
            {
                static const hashed_string s_listFloat3( "vector<float3>" );
                if ( kind == PropertyShapeKind::Points )
                    return prop._typeName == s_listFloat3;
                if ( kind == PropertyShapeKind::Cone )
                    return isPlainType( prop, getAngleTypeName() );
                if ( isVectorShapeKind( kind ) )
                    return isVectorType( prop );
                return isNumberType( prop ) || isVectorType( prop );
            }

            /** @brief 벡터 칸의 값입니다(float2 는 z 0). 다른 형식이면 0 이다. */
            static float3 readVector( const PropertyInfo& prop, const void* pInstance )
            {
                if ( isPlanarType( prop ) )
                {
                    const float2* pPlanar = prop.getValuePointer<float2>( pInstance );
                    return pPlanar != nullptr ? float3{ pPlanar->_x, pPlanar->_y, 0.0f } : float3{};
                }
                const float3* pVector = isSpatialType( prop ) ? prop.getValuePointer<float3>( pInstance ) : nullptr;
                return pVector != nullptr ? *pVector : float3{};
            }

            /** @brief 숫자 칸의 값입니다 — float32 그대로, 벡터 칸이면 그 x 다. */
            static float32 readNumber( const PropertyInfo& prop, const void* pInstance )
            {
                if ( isVectorType( prop ) )
                    return readVector( prop, pInstance )._x;
                const float32* pNumber = prop.getValuePointer<float32>( pInstance );
                return pNumber != nullptr ? *pNumber : 0.0f;
            }

            /** @brief 컴포넌트의 모양 틀입니다 — 씬 컴포넌트면 그것, 아니면 오브젝트의 주 씬 컴포넌트의 월드 위치 · 회전(배율 없이). 없으면 없음입니다. */
            static optional<PropertyShapeFrame> findFrame( const Component& component )
            {
                const SceneComponent* pScene = isA<SceneComponent>( &component ) ? static_cast<const SceneComponent*>( &component ) : nullptr;
                if ( pScene == nullptr && component.getOwner() != nullptr )
                    pScene = component.getOwner()->getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return nullopt;
                const float4x4     world = pScene->getWorldMatrix();
                const float3       axisX = float3::transformVector( float3::UnitX, world );
                const float3       axisY = float3::transformVector( float3::UnitY, world );
                const float3       axisZ = float3::transformVector( float3::UnitZ, world );
                PropertyShapeFrame frame{};
                frame._origin = pScene->getWorldPosition();
                frame._axisX  = axisX.normalizeOr( float3::UnitX, MathUtil::kEpsilon );
                frame._axisY  = axisY.normalizeOr( float3::UnitY, MathUtil::kEpsilon );
                frame._axisZ  = axisZ.normalizeOr( float3::UnitZ, MathUtil::kEpsilon );
                frame._scale  = world.getAxisLengths(); // 그리기 · 손잡이 전용이라 축 길이 근사로 충분하다
                return frame;
            }

            /** @brief 선언을 든 칸 @p prop 의 형식입니다 — 구조체 시퀀스면 원소 형식, 구조체 칸 하나면 그 형식이다. 등록 형식이 아니면 nullptr 입니다. */
            static const TypeInfo* findOwnerType( const PropertyInfo& prop, const TypeRegistry& registry )
            {
                const bool bSequence = prop._containerWrapper != nullptr && prop._containerWrapper->asSequence() != nullptr;
                return registry.findType( bSequence ? prop._elementTypeName : prop._typeName );
            }

            /** @brief 인스턴스 @p pInstance 의 선언 @p listDecl 마다 지금 그리는 모양이면 @p visit( 선언, 값, 자리 ) 를 부릅니다. */
            template <typename Visit>
            static void visitDeclarations( const vector<PropertyShapeDecl>& listDecl, const void* pInstance, const PropertyShapeFrame& frame, const PropertyShapeOwner& owner, Visit& visit )
            {
                for ( const PropertyShapeDecl& decl : listDecl )
                {
                    // 조건이 거짓인 프로퍼티(모양 열거가 다른 쪽을 고른 부피)는 인스펙터가 막는 것처럼 그리지도 끌지도 않는다.
                    if ( PropertyEditConditionExpr::getEditState( *decl._pProperty, ObjectAddress{ pInstance } ) != PropertyEditState::Enabled )
                        continue;
                    if ( decl.findSelectedKind( pInstance ).has_value() == false )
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
                vector<PropertyShapeDecl> listDecl;
                session.collectDeclarations( type, listDecl );
                visitDeclarations( listDecl, pInstance, frame, PropertyShapeOwner{}, visit );

                const TypeRegistry& registry = editor::getSubsystem<TypeRegistry>();
                for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
                {
                    const ISequenceContainerWrapper* pSequence = prop._containerWrapper != nullptr ? prop._containerWrapper->asSequence() : nullptr;
                    if ( pSequence == nullptr && prop._bIsContainer == SW_FALSE )
                    {
                        // 구조체 칸 하나(볼륨 모양 `VolumeShape _volume`)는 그 칸 자리에서 형식의 선언을 돈다. 내장 형식(float3 · 이름)은 등록 형식이 아니거나 선언이 없다.
                        const TypeInfo* pFieldType = registry.findType( prop._typeName );
                        if ( pFieldType == nullptr )
                            continue;
                        session.collectDeclarations( *pFieldType, listDecl );
                        if ( listDecl.empty() == false )
                            visitDeclarations( listDecl, prop.getRawPointer( pInstance ), frame, PropertyShapeOwner{ prop._name, 0 }, visit );
                        continue;
                    }
                    const void* pList = pSequence != nullptr ? prop.getRawPointer( pInstance ) : nullptr;
                    if ( pList == nullptr || pSequence->getSize( pList ) == 0 )
                        continue;
                    const TypeInfo* pElementType = registry.findType( prop._elementTypeName );
                    if ( pElementType == nullptr )
                        continue; // 내장 원소(float3 · 이름)다
                    session.collectDeclarations( *pElementType, listDecl );
                    if ( listDecl.empty() )
                        continue;
                    const size_t count = pSequence->getSize( pList );
                    for ( size_t index = 0; index < count; ++index )
                    {
                        visitDeclarations( listDecl, pSequence->getElementConst( pList, index ), frame, PropertyShapeOwner{ prop._name, static_cast<uint32>( index ) }, visit );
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
                    const optional<PropertyShapeFrame> frame = findFrame( *pComponent );
                    if ( frame.has_value() == false )
                        return;
                    forEachInstanceShape( *pType, pComponent, *frame, session, [&]( const PropertyShapeDecl& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
                    { visit( *pComponent, decl, value, owner ); } );
                } );
            }

            /** @brief 선언 @p decl 의 값 @p value 가 내는 손잡이를 @p outListHandle 뒤에 붙이고, 원소 선언이면 그 자리 @p owner 를 적습니다. */
            static void appendHandles( uint64 componentID, const PropertyShapeDecl& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner, vector<PropertyShapeHandle>& outListHandle )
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

            /** @brief 감시 값 `Editor.PropertyShapeNumber` — 메인 선택(하나)의 첫 float32 모양 값(반지름 · 반각)입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool readFirstNumber( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue                  = 0.0;
                const GameObject* pObject = editor::isEditorShellActive() ? editor::getMainSceneSelection().getPrimaryObject() : nullptr;
                if ( pObject == nullptr )
                    return true;
                bool bFound = false;
                forEachShape( *pObject, PropertyShapeHandleSession::get(), [&]( const Component& /*component*/, const PropertyShapeDecl& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
                {
                    const bool bNumber = isVectorShapeKind( value._kind ) == false && value._kind != PropertyShapeKind::Points;
                    if ( bFound || bNumber == false )
                        return;
                    outValue = static_cast<float64>( value._number );
                    bFound   = true;
                } );
                return true;
            }

            /** @brief 감시 값 `Editor.PropertyShapeVectorX` — 메인 선택(하나)의 첫 float3 모양 값(상자 반 크기 · 원기둥 · 화살표)의 저장 x 입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool readFirstVectorX( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue                  = 0.0;
                const GameObject* pObject = editor::isEditorShellActive() ? editor::getMainSceneSelection().getPrimaryObject() : nullptr;
                if ( pObject == nullptr )
                    return true;
                bool bFound = false;
                forEachShape( *pObject, PropertyShapeHandleSession::get(), [&]( const Component& /*component*/, const PropertyShapeDecl& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
                {
                    if ( bFound || isVectorShapeKind( value._kind ) == false )
                        return;
                    outValue = static_cast<float64>( value._vector._x );
                    bFound   = true;
                } );
                return true;
            }

            /** @brief 감시 값 `Editor.PropertyShapePointSum` — 메인 선택(하나)의 첫 점 목록의 저장 값 성분 합입니다. 없으면 0 입니다. */
            [[nodiscard]] static bool readFirstPointSum( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue                  = 0.0;
                const GameObject* pObject = editor::isEditorShellActive() ? editor::getMainSceneSelection().getPrimaryObject() : nullptr;
                if ( pObject == nullptr )
                    return true;
                bool bFound = false;
                forEachShape( *pObject, PropertyShapeHandleSession::get(), [&]( const Component& /*component*/, const PropertyShapeDecl& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
                {
                    if ( bFound || value._kind != PropertyShapeKind::Points )
                        return;
                    for ( const float3& point : value._listPoint )
                    {
                        outValue += static_cast<float64>( point._x + point._y + point._z );
                    }
                    bFound = true;
                } );
                return true;
            }

            [[nodiscard]] static bool readCommitCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( PropertyShapeHandleSession::get()._edit.getCommitCount() );
                return true;
            }

            [[nodiscard]] static bool readDrawnHandleCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( PropertyShapeHandleSession::get()._drawnHandleCount );
                return true;
            }
        };
    } // namespace

    expected<void> PropertyShapeDecl::collect( const TypeInfo& type, vector<PropertyShapeDecl>& outListDecl )
    {
        using Internal = PropertyShapeViewModelInternal;
        static const hashed_string s_shapeKey( "Shape" );
        static const hashed_string s_rangeKey( "ShapeRange" );
        static const hashed_string s_axesKey( "ShapeAxes" );
        static const hashed_string s_originKey( "ShapeOrigin" );
        static const hashed_string s_scaleKey( "ShapeScale" );
        static const hashed_string s_centerKey( "ShapeCenter" );
        static const hashed_string s_rotationKey( "ShapeRotation" );
        static const hashed_string s_selectorKey( "ShapeSelector" );
        for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
        {
            const string* pShape = prop.findCustomMeta( s_shapeKey );
            if ( pShape == nullptr )
                continue;
            // `Box|Cylinder` — 여럿이면 고르는 열거가 정한다.
            vector<PropertyShapeKind> listKind;
            for ( const string_view part : StringUtil::split( *pShape, Internal::kKindSeparator ) )
            {
                const optional<PropertyShapeKind> kind = Internal::findKind( string( StringUtil::trim( part ) ) );
                if ( kind.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "unknown Shape (Sphere, Box, Cone, Arrow, Circle, Capsule, Cylinder, Points, Rect)", prop._name.view() } );
                if ( Internal::isValueTypeAccepted( *kind, prop ) == false )
                {
                    return unexpected( Error{ ErrorKind::InvalidArgument,
                                              "Shape value type mismatch (Box/Arrow/Cylinder: float3 or float2, Cone: Radians, Points: vector<float3>, the others: float32 or the x of a float3/float2)",
                                              prop._name.view() } );
                }
                listKind.push_back( *kind );
            }
            PropertyShapeDecl decl{};
            decl._pProperty = &prop;
            decl._kind      = listKind.front();
            for ( const PropertyShapeKind kind : listKind )
            {
                decl._kindMask = static_cast<uint16>( decl._kindMask | Internal::toKindBit( kind ) );
            }
            const string* pSelector = prop.findCustomMeta( s_selectorKey );
            if ( pSelector != nullptr )
            {
                const PropertyInfo* pSelectorProp = type.findPropertyInHierarchy( hashed_string{ pSelector->c_str() } );
                const EnumInfo*     pEnum         = pSelectorProp != nullptr ? editor::getSubsystem<TypeRegistry>().findEnum( pSelectorProp->_typeName ) : nullptr;
                if ( pEnum == nullptr || Internal::isEveryKindEnumerator( *pEnum, listKind ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeSelector needs an enum property with an enumerator named after each listed shape", prop._name.view() } );
                decl._pSelectorProperty = pSelectorProp;
                decl._pSelectorEnum     = pEnum;
            }
            else if ( listKind.size() > 1 )
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "Shape=A|B needs ShapeSelector=<enum property>", prop._name.view() } );
            }
            const bool    bSelected = decl._pSelectorProperty != nullptr;
            const bool    bRange    = VectorUtil::containsIf( listKind, []( PropertyShapeKind kind )
                  { return Internal::usesRange( kind ); } );
            const string* pRange    = prop.findCustomMeta( s_rangeKey );
            if ( bRange )
            {
                const PropertyInfo* pRangeProp = pRange != nullptr ? type.findPropertyInHierarchy( hashed_string{ pRange->c_str() } ) : nullptr;
                if ( pRangeProp == nullptr || Internal::isNumberType( *pRangeProp ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "Shape=Cone/Capsule/Rect needs ShapeRange=<float32 property of the same type>", prop._name.view() } );
                decl._pRangeProperty = pRangeProp;
            }
            else if ( pRange != nullptr )
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeRange is only for Shape=Cone/Capsule/Rect", prop._name.view() } );
            }
            const string* pAxes = prop.findCustomMeta( s_axesKey );
            if ( pAxes != nullptr )
            {
                const optional<PropertyShapeAxes> axes = Internal::findAxes( *pAxes );
                if ( axes.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeAxes is Local, World or Yaw", prop._name.view() } );
                decl._axes = *axes;
            }
            const string* pOrigin = prop.findCustomMeta( s_originKey );
            if ( pOrigin != nullptr )
            {
                const bool bSingleCapsule = decl._kind == PropertyShapeKind::Capsule && bSelected == false;
                const bool bKnownOrigin   = *pOrigin == "Base" || *pOrigin == "Center";
                if ( bSingleCapsule == false || bKnownOrigin == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeOrigin is Base or Center, only for a single Shape=Capsule", prop._name.view() } );
                decl._bBaseOrigin = *pOrigin == "Base" ? 1 : 0;
            }
            const string* pCenter = prop.findCustomMeta( s_centerKey );
            if ( pCenter != nullptr )
            {
                const PropertyInfo* pCenterProp = type.findPropertyInHierarchy( hashed_string{ pCenter->c_str() } );
                if ( pCenterProp == nullptr || Internal::isVectorType( *pCenterProp ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeCenter needs a float3 or float2 property of the same type", prop._name.view() } );
                decl._pCenterProperty = pCenterProp;
            }
            const string* pRotation = prop.findCustomMeta( s_rotationKey );
            if ( pRotation != nullptr )
            {
                const PropertyInfo* pRotationProp = type.findPropertyInHierarchy( hashed_string{ pRotation->c_str() } );
                const bool          bAccepted     = pRotationProp != nullptr && ( Internal::isSpatialType( *pRotationProp ) || Internal::isPlainType( *pRotationProp, Internal::getAngleTypeName() ) );
                if ( bAccepted == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "ShapeRotation needs a float3 (Euler angles in radians) or Radians (turn about local Z) property of the same type", prop._name.view() } );
                decl._pRotationProperty = pRotationProp;
            }
            const string* pScale = prop.findCustomMeta( s_scaleKey );
            if ( pScale != nullptr )
            {
                const optional<PropertyShapeScaleRule> rule      = Internal::findScaleRule( *pScale );
                const bool                             bScalable = VectorUtil::containsIf( listKind, []( PropertyShapeKind kind ) // 반각 · 방향은 배율과 상관없다
                                            { return kind == PropertyShapeKind::Cone || kind == PropertyShapeKind::Arrow; } ) == false;
                const bool                             bPoints   = VectorUtil::contains( listKind, PropertyShapeKind::Points );
                // 월드 행렬 그대로(Transform)는 축마다 배율을 받을 수 있는 모양만이다 — 원 · 캡슐은 쓰는 쪽(물리)이 한 배율만 먹인다.
                const bool bPerAxisScale = VectorUtil::containsIf( listKind, []( PropertyShapeKind kind )
                { return kind != PropertyShapeKind::Points && kind != PropertyShapeKind::Box && kind != PropertyShapeKind::Sphere &&
                         kind != PropertyShapeKind::Cylinder; } ) == false;
                const bool bFits         = rule.has_value() &&
                                   ( *rule == PropertyShapeScaleRule::None || ( *rule == PropertyShapeScaleRule::Transform ? bPerAxisScale : bPoints == false ) );
                if ( bFits == false || bScalable == false )
                {
                    return unexpected( Error{ ErrorKind::InvalidArgument,
                                              "ShapeScale is None, Physics, Physics2D or Transform, not for Shape=Cone/Arrow; Transform is for Points/Box/Sphere/Cylinder, Points takes None or Transform",
                                              prop._name.view() } );
                }
                decl._scaleRule = *rule;
            }
            outListDecl.push_back( decl );
        }
        return {};
    }

    optional<PropertyShapeKind> PropertyShapeDecl::findSelectedKind( const void* pInstance ) const
    {
        if ( _pSelectorProperty == nullptr )
            return _kind;
        const void* pValue = _pSelectorProperty->getRawPointer( pInstance );
        if ( pValue == nullptr )
            return nullopt;
        const hashed_string               name = _pSelectorEnum->getNameByValue( _pSelectorEnum->readValueFromMemory( pValue ) );
        const optional<PropertyShapeKind> kind = PropertyShapeViewModelInternal::findKind( string( name.c_str() ) );
        if ( kind.has_value() == false || ( _kindMask & PropertyShapeViewModelInternal::toKindBit( *kind ) ) == 0 )
            return nullopt;
        return kind;
    }

    PropertyShapeValue PropertyShapeDecl::makeValue( const void* pInstance, const PropertyShapeFrame& frame ) const
    {
        PropertyShapeValue value{};
        value._frame       = frame;
        value._kind        = findSelectedKind( pInstance ).value_or( _kind ); // 열거자 밖 값은 부르는 쪽(`forEachShape`)이 미리 거른다
        value._bBaseOrigin = _bBaseOrigin;
        using Internal     = PropertyShapeViewModelInternal;
        if ( _pCenterProperty != nullptr )
        {
            // 쓰는 쪽은 `float3::transform( _center, world )` 다 — 축(회전) × 배율 크기가 행렬의 행이라 같은 점이다. float2(2D 셰이프)는 z 0 이다.
            const float3 center  = Internal::readVector( *_pCenterProperty, pInstance );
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
                value._frame._axisX     = frame.toWorldVector( float3::transform( float3::UnitX, local ) );
                value._frame._axisY     = frame.toWorldVector( float3::transform( float3::UnitY, local ) );
                value._frame._axisZ     = frame.toWorldVector( float3::transform( float3::UnitZ, local ) );
            }
        }
        Internal::applyAxes( _axes, value._frame );
        if ( isVectorShapeKind( value._kind ) )
        {
            value._vector  = Internal::readVector( *_pProperty, pInstance );
            value._bPlanar = Internal::isPlanarType( *_pProperty ) ? 1 : 0;
        }
        else if ( value._kind == PropertyShapeKind::Cone )
        {
            const Radians* pAngle = _pProperty->getValuePointer<Radians>( pInstance );
            value._number         = pAngle != nullptr ? pAngle->radians() : 0.0f;
        }
        else if ( value._kind == PropertyShapeKind::Points )
        {
            const vector<float3>* pListPoint = _pProperty->getValuePointer<vector<float3>>( pInstance );
            if ( pListPoint != nullptr )
                value._listPoint = *pListPoint;
        }
        else
        {
            value._number = Internal::readNumber( *_pProperty, pInstance ); // 벡터 칸이면 그 x(지역 볼륨의 구 반지름)
        }
        if ( _pRangeProperty != nullptr )
            value._range = Internal::readNumber( *_pRangeProperty, pInstance );
        Internal::applyScaleRule( _scaleRule, frame._scale, value );
        return value;
    }

    PropertyShapeHandleEdit::PropertyShapeHandleEdit()
        : _pBefore{}
        , _undoLabel{}
        , _object{}
        , _commitCount{ 0 }
        , _bChanged{ 0 }
    {
    }

    PropertyShapeHandleEdit::~PropertyShapeHandleEdit() = default;

    void PropertyShapeHandleEdit::gather( GameObjectHandle dragged, PropertyShapeHandleViewState& outState )
    {
        outState._object     = GameObjectHandle{};
        outState._bAvailable = false;
        outState._listHandle.clear();
        GameObject* pObject = nullptr;
        if ( dragged.isValid() )
            pObject = editor::findGameObject( dragged );
        else if ( editor::getMainSceneSelection().getSelectedObjectCount() == 1 )
            pObject = editor::getMainSceneSelection().getPrimaryObject();
        const bool bLive = pObject != nullptr && pObject->isPendingDestroy() == false;
        if ( bLive == false || EditorPlaySessionSubsystem::allowsSceneEdits() == false )
            return;
        PropertyShapeHandleSession& session = PropertyShapeHandleSession::get();
        PropertyShapeViewModelInternal::forEachShape( *pObject, session,
                                                      [&]( const Component& component, const PropertyShapeDecl& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
        { PropertyShapeViewModelInternal::appendHandles( component.getComponentID(), decl, value, owner, outState._listHandle ); } );
        outState._object     = pObject->getHandle();
        outState._bAvailable = outState._listHandle.empty() == false;
    }

    bool PropertyShapeHandleEdit::applyDragTo( MutableObjectAddress root, const TypeInfo& type, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry )
    {
        // 값을 읽는 자리(`pTarget` · `pTargetType`)는 원소 필드면 그 원소다. 쓰기는 늘 뿌리에서 경로로 한다(인스펙터와 같은 길).
        void*               pTarget     = root.get();
        const TypeInfo*     pTargetType = &type;
        PropertyEditRequest request{};
        request._path._root = handle.getRootProperty();
        if ( handle._listProperty.empty() == false )
        {
            const PropertyInfo*              pListProp = type.findPropertyInHierarchy( handle._listProperty );
            const ISequenceContainerWrapper* pSequence = pListProp != nullptr && pListProp->_containerWrapper != nullptr ? pListProp->_containerWrapper->asSequence() : nullptr;
            if ( pListProp == nullptr )
                return false;
            if ( pSequence != nullptr )
            {
                void* pList = pListProp->getRawPointer( root.get() );
                if ( pList == nullptr || handle._listIndex >= pSequence->getSize( pList ) )
                    return false; // 끄는 사이 원소가 사라졌다
                pTarget = pSequence->getElement( pList, handle._listIndex );
                request._path._listNode.push_back( PropertyPathNode{ hashed_string{}, handle._listIndex, PropertyPathStep::Element } );
            }
            else
            {
                pTarget = pListProp->getRawPointer( root.get() ); // 구조체 칸 하나
            }
            pTargetType = PropertyShapeViewModelInternal::findOwnerType( *pListProp, registry );
            if ( pTarget == nullptr || pTargetType == nullptr )
                return false;
            request._path._listNode.push_back( PropertyPathNode{ handle._property, 0, PropertyPathStep::Field } );
        }
        const PropertyInfo* pProp = pTargetType->findPropertyInHierarchy( handle._property );
        if ( pProp == nullptr )
            return false;
        using Internal = PropertyShapeViewModelInternal;
        // 벡터 칸 쓰기 — float2(2D 셰이프)는 z 를 버리고 그 형식으로 넘긴다. 같은 값이면 쓰지 않는다.
        const auto writeVector = [&]( const float3& next ) -> bool
        {
            const float3 before = Internal::readVector( *pProp, pTarget );
            if ( before == next )
                return false;
            request._kind  = PropertyEditKind::SetValue;
            request._value = Internal::isPlanarType( *pProp ) ? TaskValue{
                                                                    float2{ next._x, next._y }
            }
                                                              : TaskValue{ next };
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && Internal::readVector( *pProp, pTarget ) != before;
        };
        if ( handle.isVectorValue() )
            return writeVector( handle.computeDraggedVector( ray ) );
        if ( handle._kind != PropertyShapeHandleKind::Point && Internal::isVectorType( *pProp ) )
        {
            // 숫자 모양을 벡터 칸에 단 것이다(지역 볼륨의 구 반지름 = `_halfExtents.x`) — x 만 바꾸고 나머지 축은 지킨다.
            float3 next = Internal::readVector( *pProp, pTarget );
            next._x     = handle.computeDraggedNumber( ray );
            return writeVector( next );
        }
        if ( handle._kind == PropertyShapeHandleKind::Point )
        {
            const vector<float3>* pListPoint   = pProp->getValuePointer<vector<float3>>( pTarget );
            const float3          dragged      = handle.computeDraggedVector( ray );
            const bool            bPointExists = pListPoint != nullptr && handle._elementIndex < pListPoint->size();
            if ( bPointExists == false || ( *pListPoint )[handle._elementIndex] == dragged )
                return false; // 끄는 사이 점이 사라졌다
            request._kind  = PropertyEditKind::SetValue;
            request._value = TaskValue{ dragged };
            request._path._listNode.push_back( PropertyPathNode{ hashed_string{}, handle._elementIndex, PropertyPathStep::Element } );
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied;
        }
        if ( pProp->_typeName == Internal::getAngleTypeName() )
        {
            const Radians* pCurrent = pProp->getValuePointer<Radians>( pTarget );
            if ( pCurrent == nullptr )
                return false;
            const Radians before = *pCurrent;
            request._kind        = PropertyEditKind::SetNumber; // 각의 숫자는 도다(`PackedValueTraits<Radians>`) — 끈 라디안을 도로 넘겨 범위도 도로 자른다
            request._number      = static_cast<float64>( handle.computeDraggedNumber( ray ) ) * Radians::kDegreesPerRadian;
            return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && *pProp->getValuePointer<Radians>( pTarget ) != before;
        }
        const float32* pCurrent = pProp->getValuePointer<float32>( pTarget );
        if ( pCurrent == nullptr )
            return false;
        const float32 before = *pCurrent;
        request._kind        = PropertyEditKind::SetNumber; // 허용 범위(`Min` · `Max`)로 자른다 — 인스펙터 칸과 같은 길
        request._number      = static_cast<float64>( handle.computeDraggedNumber( ray ) );
        return request.applyTo( root, type, registry ) == PropertyEditResult::Applied && *pProp->getValuePointer<float32>( pTarget ) != before;
    }

    bool PropertyShapeHandleEdit::applyDrag( Component& component, const PropertyShapeHandle& handle, const Ray& ray, const TypeRegistry& registry )
    {
        const TypeInfo* pType = component.getTypeInfo();
        if ( pType == nullptr || applyDragTo( MutableObjectAddress{ &component }, *pType, handle, ray, registry ) == false )
            return false;
        // 인스펙터의 쓰기 길(`PropertyGridViewModel` 의 씬 편집 적용)과 같다 — 알림을 빠뜨리면 값에 반응하는 상태(렌더 · 물리)가 어긋난다.
        component.onPropertyChanged( handle.getRootProperty() );
        if ( component.getOwner() != nullptr )
            (void)ObjectValidation::reportGameObject( *component.getOwner(), false );
        return true;
    }

    void PropertyShapeHandleEdit::apply( const vector<PropertyShapeHandleCommand>& listCommand )
    {
        for ( const PropertyShapeHandleCommand& command : listCommand )
        {
            switch ( command._kind )
            {
                case PropertyShapeHandleCommandKind::Capture:
                    capture( command );
                    break;
                case PropertyShapeHandleCommandKind::Drag:
                    drag( command );
                    break;
                case PropertyShapeHandleCommandKind::End:
                    end( command._bCommit );
                    break;
            }
        }
    }

    void PropertyShapeHandleEdit::capture( const PropertyShapeHandleCommand& command )
    {
        GameObject*         pObject    = editor::findGameObject( command._object );
        const Component*    pComponent = pObject != nullptr ? pObject->findComponentByID( command._handle._componentID ) : nullptr;
        const TypeInfo*     pType      = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
        const bool          bElement   = command._handle._listProperty.empty() == false;
        const PropertyInfo* pListProp  = pType != nullptr && bElement ? pType->findPropertyInHierarchy( command._handle._listProperty ) : nullptr;
        const TypeInfo*     pOwnerType = bElement ? ( pListProp != nullptr ? PropertyShapeViewModelInternal::findOwnerType( *pListProp, editor::getSubsystem<TypeRegistry>() ) : nullptr ) : pType;
        const PropertyInfo* pProp      = pOwnerType != nullptr ? pOwnerType->findPropertyInHierarchy( command._handle._property ) : nullptr;
        const string        display    = pProp != nullptr ? pProp->_metadata->getEditor()._displayName : string{};
        _object                        = command._object;
        _pBefore                       = pObject != nullptr ? make_unique<expected<ObjectSnapshot>>( EditorTransaction::captureSnapshot( pObject ) ) : unique_ptr<expected<ObjectSnapshot>>{};
        _undoLabel                     = "Edit ";
        _undoLabel += display.empty() ? string{ command._handle._property.view() } : display;
        _bChanged = 0;
    }

    void PropertyShapeHandleEdit::drag( const PropertyShapeHandleCommand& command )
    {
        GameObject* pObject    = editor::findGameObject( command._object );
        Component*  pComponent = pObject != nullptr ? pObject->findComponentByID( command._handle._componentID ) : nullptr;
        if ( pComponent != nullptr && applyDrag( *pComponent, command._handle, command._ray, editor::getSubsystem<TypeRegistry>() ) )
            _bChanged = 1;
    }

    PropertyShapeDragEnd PropertyShapeHandleEdit::decideEnd( bool bCommit, bool bChanged, bool bSnapshot, EditorSceneEditRoute route, bool bObjectAlive )
    {
        if ( bChanged == false || bObjectAlive == false )
            return PropertyShapeDragEnd::None;
        return bCommit && bSnapshot && route == EditorSceneEditRoute::Record ? PropertyShapeDragEnd::Record : PropertyShapeDragEnd::Lost;
    }

    void PropertyShapeHandleEdit::end( bool bCommit )
    {
        GameObject* const pObject  = editor::findGameObject( _object );
        const bool        bChanged = _bChanged != 0 && pObject != nullptr;
        // 바뀐 끌기만 길을 묻는다. 거절 이유 로그(`Editor.SceneEditRefused`)는 잃을 편집이 있을 때만 남긴다.
        const EditorSceneEditRoute route  = bChanged ? EditorPlaySessionSubsystem::routeSceneEdit( _undoLabel.c_str() ) : EditorSceneEditRoute::Refused;
        const PropertyShapeDragEnd action = decideEnd( bCommit, _bChanged != 0, _pBefore != nullptr && _pBefore->has_value(), route, pObject != nullptr );
        if ( action == PropertyShapeDragEnd::Record )
        {
            EditorTransaction transaction;
            EditorSceneCommands::commitModify( transaction, pObject, *_pBefore, _undoLabel );
            ++_commitCount;
        }
        else if ( action == PropertyShapeDragEnd::Lost )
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

    PropertyShapeHandleSession& PropertyShapeHandleSession::get()
    {
        return getEditorState<PropertyShapeHandleSession>();
    }

    void PropertyShapeHandleSession::collectDeclarations( const TypeInfo& type, vector<PropertyShapeDecl>& outListDecl )
    {
        // 선택한 오브젝트 · 컴포넌트마다 프레임마다 부른다 — 메타 글을 다시 풀지 않게 타입마다 모아 둔다. 핫 리로드가 타입을 바꾸면 세대가 올라 비운다.
        // 알린 타입 목록도 주소가 열쇠라 함께 비운다. 다시 읽은 타입이 옛 주소에 놓여도 틀린 선언을 다시 알린다.
        const uint32 generation = TypeRegistry::getGeneration();
        if ( generation != _declarationGeneration )
        {
            _mapDeclaration.clear();
            _listReportedType.clear();
            _declarationGeneration = generation;
        }
        const auto cached = _mapDeclaration.find( &type );
        if ( cached != _mapDeclaration.end() )
        {
            outListDecl = cached->second;
            return;
        }
        outListDecl.clear();
        const expected<void> result = PropertyShapeDecl::collect( type, outListDecl );
        if ( result.has_value() )
        {
            _mapDeclaration[&type] = outListDecl;
            return;
        }
        outListDecl.clear();
        _mapDeclaration[&type] = outListDecl; // 틀린 선언은 빈 목록으로 둔다 — 오류는 아래에서 한 번만 알린다
        if ( VectorUtil::contains( _listReportedType, &type ) )
            return;
        _listReportedType.push_back( &type );
        SW_LOG_ERROR_ID( "PropertyShape.InvalidDeclaration", "%#: %# - no shape is drawn for this type", type._fullyQualifiedName.c_str(), result.error() );
    }

    void PropertyShapeHandleSession::collectInstanceHandles( const TypeInfo& type, const void* pInstance, const PropertyShapeFrame& frame, uint64 componentID,
                                                             vector<PropertyShapeHandle>& outListHandle )
    {
        PropertyShapeViewModelInternal::forEachInstanceShape( type, pInstance, frame, *this, [&]( const PropertyShapeDecl& decl, const PropertyShapeValue& value, const PropertyShapeOwner& owner )
        { PropertyShapeViewModelInternal::appendHandles( componentID, decl, value, owner, outListHandle ); } );
    }

    void PropertyShapeGatherer::gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
    {
        if ( args._pObjectManager == nullptr )
            return;
        EditorVisualizerLine prototype{};
        prototype._thickness                = PropertyShapeViewModelInternal::kLineThickness;
        prototype._colorRole                = EditorVisualizerColorRole::SelectionOutline; // 선택한 오브젝트의 값이다 — 강조색은 선택에만(에디터 화면 규칙)
        prototype._color._w                 = PropertyShapeViewModelInternal::kLineAlpha;
        PropertyShapeHandleSession& session = PropertyShapeHandleSession::get();
        for ( const GameObjectHandle handle : editor::getMainSceneSelection().getSelectedHandles() )
        {
            const GameObject* pObject = editor::findGameObject( handle );
            const bool        bActive = pObject != nullptr && pObject->isPendingDestroy() == false && pObject->isActiveInHierarchy();
            if ( bActive == false )
                continue;
            PropertyShapeViewModelInternal::forEachShape( *pObject, session,
                                                          [&]( const Component& /*component*/, const PropertyShapeDecl& /*decl*/, const PropertyShapeValue& value, const PropertyShapeOwner& /*owner*/ )
            { value.addLines( prototype, outDrawList ); } );
        }
    }

    SW_AUTOMATION_WATCH( editorPropertyShapeCommitCount, "Editor.PropertyShapeCommitCount", "Declared property shape handle drags that finished and left an undo entry",
                         &PropertyShapeViewModelInternal::readCommitCount, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeHandleCount, "Editor.PropertyShapeHandleCount", "Declared property shape handles drawn in the last frame",
                         &PropertyShapeViewModelInternal::readDrawnHandleCount, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeNumber, "Editor.PropertyShapeNumber", "First float32 declared shape value (radius, half angle) of the single selected object (0 when none)",
                         &PropertyShapeViewModelInternal::readFirstNumber, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapeVectorX, "Editor.PropertyShapeVectorX", "Stored x of the first float3 declared shape value (box half size, cylinder radius) of the single selected object (0 when none)",
                         &PropertyShapeViewModelInternal::readFirstVectorX, Simulation );
    SW_AUTOMATION_WATCH( editorPropertyShapePointSum, "Editor.PropertyShapePointSum", "Sum of the stored components of the first declared point list of the single selected object (0 when none)",
                         &PropertyShapeViewModelInternal::readFirstPointSum, Simulation );
} // namespace sw::editor
