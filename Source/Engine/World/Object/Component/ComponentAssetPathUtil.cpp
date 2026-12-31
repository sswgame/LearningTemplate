#include "pch.h"

#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"

#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    struct AssetPathValueTypeInfo
    {
        const hashed_string& ( *_pGetTypeName )();            ///< 리플렉션 형식 이름(`PropertyInfo::_typeName` · 원소 형식 이름과 견준다)
        string_view ( *_pGetPath )( const void* pValue );     ///< 경로 글(파일이 아닌 값은 빈 글)
        bool ( *_pAssign )( void* pValue, string_view path ); ///< 경로를 바꾼다(받지 않으면 false 이고 값은 그대로)
    };

    namespace
    {
        struct ComponentAssetPathUtilInternal
        {
            static const hashed_string& getDataPathType()
            {
                static const hashed_string s_dataPathType( DataPath::kTypeName );
                return s_dataPathType;
            }

            static const hashed_string& getAssetRefType()
            {
                static const hashed_string s_assetRefType( AssetRefBase::kTypeName );
                return s_assetRefType;
            }

            static string_view getAssetRefPath( const void* pValue )
            {
                const AssetRefBase* const pRef = static_cast<const AssetRefBase*>( pValue );
                return pRef->isBuiltin() ? string_view{} : string_view( pRef->path() ); // 내장 에셋(`Cube`) · 렌더 텍스처는 파일이 아니다 — 프리로드 · 핫 리로드가 파일로 찾지 않게
            }

            static bool assignAssetRef( void* pValue, string_view path )
            {
                return static_cast<AssetRefBase*>( pValue )->assign( path ); // 종류가 맞지 않으면 이유를 남긴다
            }

            static string_view getDataPath( const void* pValue )
            {
                const DataPath& value = *static_cast<const DataPath*>( pValue );
                return value.isSet() ? string_view( value.get() ) : string_view{};
            }

            /** @brief 데이터 읽기와 같은 처리기가 넣는다 — 코드는 `DataPath` 에 값을 대입하지 못한다. */
            static bool assignDataPath( void* pValue, string_view path )
            {
                return ValueSerializer::parseTextValue( MutableValueAddress{ pValue }, getDataPathType(), path, SerializeContext::getDefault( SerializePurpose::Authoring ) );
            }

            /** @brief 형식 @p typeName 이 에셋 경로 값의 형식이면 그 줄입니다. 아니면 nullptr 입니다. 형식 표는 여기 하나다. */
            static const AssetPathValueTypeInfo* findValueType( const hashed_string& typeName )
            {
                static constexpr AssetPathValueTypeInfo kArrType[] = {
                    {&getAssetRefType, &getAssetRefPath, &assignAssetRef},
                    {&getDataPathType,     &getDataPath, &assignDataPath},
                };
                for ( const AssetPathValueTypeInfo& type : kArrType )
                {
                    if ( typeName == type._pGetTypeName() )
                        return &type;
                }
                return nullptr;
            }

            /** @brief 경로 칸의 값 하나(@p pValue, 형식 @p typeName)가 에셋 경로 형식이면 알린다. */
            static void visitPathValue( void* pValue, const hashed_string& typeName, const PropertyInfo& topProperty, const ComponentAssetPathUtil::Visitor& visit )
            {
                const AssetPathValueTypeInfo* const pType = pValue != nullptr ? findValueType( typeName ) : nullptr;
                if ( pType != nullptr )
                    visit( ComponentAssetPathUtil::Value{ pValue, pType, &topProperty } );
            }

            /**
             * @brief 칸 하나를 봅니다(값 순회는 `ReflectPropertyVisitor`, 기반 칸 · 구조체 값 · 구조체 원소까지). 경로 칸이면 그 값(시퀀스면 원소마다)을 알리고 내려가지 않는다.
             * @param pInOutTopProperty 지금 칸이 든 맨 위 칸이다 — 깊이 0 칸에서 정하고 안쪽 칸이 물려받는다
             */
            static ReflectVisitFlow visitField( const ReflectVisitField& field, const PropertyInfo*& pInOutTopProperty, const ComponentAssetPathUtil::Visitor& visit )
            {
                const PropertyInfo& prop = field._property;
                if ( field._depth == 0 )
                    pInOutTopProperty = &prop;
                if ( field._pValue == nullptr || prop.hasValueAccessor() )
                    return ReflectVisitFlow::SkipChildren;                                                                             // 비트필드는 경로가 아니고, 접근자 칸은 값이 객체 밖이라 주소로 고칠 수 없다
                const ISequenceContainerWrapper* const pSequence = prop._bIsContainer == SW_TRUE ? prop.findStateSequence() : nullptr; // 원소를 제자리에서 쓰는 평평한 시퀀스만 — 경로를 주소로 고친다
                if ( prop._bIsContainer == SW_TRUE && pSequence == nullptr )
                    return ReflectVisitFlow::SkipChildren;
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::AssetPath ) == false )
                    return ReflectVisitFlow::Continue;
                if ( pSequence == nullptr )
                {
                    visitPathValue( field._pValue, prop._typeName, *pInOutTopProperty, visit );
                    return ReflectVisitFlow::SkipChildren;
                }
                for ( size_t index = 0; index < pSequence->getSize( field._pValue ); ++index )
                {
                    visitPathValue( pSequence->getElement( field._pValue, index ), prop._container._elementTypeName, *pInOutTopProperty, visit );
                }
                return ReflectVisitFlow::SkipChildren;
            }
        };
    } // namespace

    string_view ComponentAssetPathUtil::Value::getPath() const
    {
        return _pType->_pGetPath( _pValue );
    }

    bool ComponentAssetPathUtil::Value::assign( string_view path ) const
    {
        return _pType->_pAssign( _pValue, path );
    }

    void ComponentAssetPathUtil::forEachAssetPath( Component& component, const Visitor& visit )
    {
        const TypeInfo* const pType = component.getTypeInfo();
        if ( pType != nullptr )
            forEachTypeAssetPath( *pType, &component, visit );
    }

    void ComponentAssetPathUtil::appendActionListPaths( string_view actionList, vector<string>& inoutListPath )
    {
        for ( const string_view callText : GameActionCall::splitCallList( actionList ) )
        {
            const ActionEntry* pEntry = nullptr;
            InstancedStruct    params;
            if ( GameActionCall::tryReadProperties( callText, pEntry, params ).has_value() == false )
                continue;
            forEachTypeAssetPath( *params.getType(), params.getInstance(), SW_DELEGATE_LAMBDA( Visitor, [&inoutListPath]( const Value& value )
            {
                const string_view path = value.getPath();
                if ( path.empty() == false )
                    inoutListPath.emplace_back( path );
            } ) );
        }
    }

    void ComponentAssetPathUtil::appendComponentActionPaths( Component& component, vector<string>& inoutListPath )
    {
        const TypeInfo* const pType = component.getTypeInfo();
        if ( pType == nullptr )
            return;
        const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
        ReflectVisitParams  params;
        params._bIntoValues = SW_TRUE;
        const ReflectPropertyVisitor propertyVisitor{ registry, params };
        const hashed_string          metaName( GameActionCall::kListMetaName );
        (void)propertyVisitor.visitProperties( *pType, &component, [&registry, &metaName, &inoutListPath]( const ReflectVisitField& field )
        {
            const PropertyInfo& prop      = field._property;
            const bool          bReadable = field._pValue != nullptr && prop.hasValueAccessor() == false;
            if ( bReadable == false || prop._metadata->getEditor()._customMeta.find( metaName ) == nullptr )
                return ReflectVisitFlow::Continue;
            const bool bString = prop._bIsContainer == SW_FALSE && prop.resolveValueTypes( registry )._builtinIndex == ReflectBuiltinOf<string>::kIndex;
            if ( bString )
                appendActionListPaths( *static_cast<const string*>( field._pValue ), inoutListPath );
            return ReflectVisitFlow::Continue;
        } );
    }

    void ComponentAssetPathUtil::forEachTypeAssetPath( const TypeInfo& type, void* pInstance, const Visitor& visit )
    {
        ReflectVisitParams params;
        params._bIntoValues = SW_TRUE;
        const ReflectPropertyVisitor propertyVisitor{ engine::EngineScopeUtil::getSubsystem<TypeRegistry>(), params }; // 필수 서비스: 리플렉션 컴포넌트가 있으면 레지스트리가 있다
        const PropertyInfo*          pTopProperty = nullptr;
        (void)propertyVisitor.visitProperties( type, pInstance, [&pTopProperty, &visit]( const ReflectVisitField& field )
        { return ComponentAssetPathUtilInternal::visitField( field, pTopProperty, visit ); } ); // 깊이 한도는 걷기가 로그를 남기고 멈춘다
    }
} // namespace sw
