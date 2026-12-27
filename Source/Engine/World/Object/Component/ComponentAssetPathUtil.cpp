#include "pch.h"

#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"

#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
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
    namespace
    {
        struct ComponentAssetPathUtilInternal
        {
            static const hashed_string& getDataPathType()
            {
                static const hashed_string s_dataPathType( DataPath::kTypeName );
                return s_dataPathType;
            }

            /** @brief 형식 @p typeName 이 에셋 경로 값의 형식이면 그 종류입니다(`AssetRef` · `DataPath`). 아니면 nullopt 입니다. */
            static optional<AssetPathValueKind> findValueKind( const hashed_string& typeName )
            {
                static const hashed_string s_assetRefType( AssetRefBase::kTypeName );
                if ( typeName == s_assetRefType )
                    return AssetPathValueKind::AssetRef;
                if ( typeName == getDataPathType() )
                    return AssetPathValueKind::DataPath;
                return nullopt;
            }

            /** @brief 경로 칸의 값 하나(@p pValue, 형식 @p typeName)가 에셋 경로 형식이면 알린다. */
            static void visitPathValue( void* pValue, const hashed_string& typeName, const PropertyInfo& topProperty, const AssetPathVisitor& visit )
            {
                const optional<AssetPathValueKind> kind = pValue != nullptr ? findValueKind( typeName ) : nullopt;
                if ( kind.has_value() )
                    visit( AssetPathValue{ pValue, *kind, &topProperty } );
            }

            /**
             * @brief 칸 하나를 봅니다(값 순회는 `ReflectPropertyVisitor`, 기반 칸 · 구조체 값 · 구조체 원소까지). 경로 칸이면 그 값(시퀀스면 원소마다)을 알리고 내려가지 않는다.
             * @param pInOutTopProperty 지금 칸이 든 맨 위 칸이다 — 깊이 0 칸에서 정하고 안쪽 칸이 물려받는다
             */
            static ReflectVisitFlow visitField( const ReflectVisitField& field, const PropertyInfo*& pInOutTopProperty, const AssetPathVisitor& visit )
            {
                const PropertyInfo& prop = field._property;
                if ( field._depth == 0 )
                    pInOutTopProperty = &prop;
                if ( field._pValue == nullptr || prop.hasValueAccessor() )
                    return ReflectVisitFlow::SkipChildren;                                                                             // 비트필드는 경로가 아니고, 접근자 칸은 값이 객체 밖이라 주소로 고칠 수 없다
                const ISequenceContainerWrapper* const pSequence = prop._bIsContainer == SW_TRUE ? prop.findStateSequence() : nullptr; // 원소를 제자리에서 쓰는 평평한 시퀀스만 — 경로를 주소로 고친다
                if ( prop._bIsContainer == SW_TRUE && pSequence == nullptr )
                    return ReflectVisitFlow::SkipChildren;
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::kAssetPath ) == false )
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

    string_view AssetPathValue::getPath() const
    {
        switch ( _kind )
        {
            case AssetPathValueKind::AssetRef:
            {
                const AssetRefBase* const pValue = static_cast<const AssetRefBase*>( _pValue );
                return pValue->isBuiltin() ? string_view{} : string_view( pValue->path() ); // 내장 에셋(`Cube`) · 렌더 텍스처는 파일이 아니다 — 프리로드 · 핫 리로드가 파일로 찾지 않게
            }
            case AssetPathValueKind::DataPath:
            {
                const DataPath& value = *static_cast<const DataPath*>( _pValue );
                return value.isSet() ? string_view( value.get() ) : string_view{};
            }
        }
        return {};
    }

    bool AssetPathValue::assign( string_view path ) const
    {
        switch ( _kind )
        {
            case AssetPathValueKind::AssetRef:
                return static_cast<AssetRefBase*>( _pValue )->assign( path ); // 종류가 맞지 않으면 이유를 남긴다
            case AssetPathValueKind::DataPath:                                // 데이터 읽기와 같은 처리기가 넣는다 — 코드는 값을 대입하지 못한다
                return ValueSerializer::parseTextValue( MutableValueAddress{ _pValue }, ComponentAssetPathUtilInternal::getDataPathType(), path, SerializeContext::getDefault( SerializePurpose::Authoring ) );
        }
        return false;
    }

    void ComponentAssetPathUtil::forEachAssetPath( Component& component, const AssetPathVisitor& visit )
    {
        const TypeInfo* const pType = component.getTypeInfo();
        if ( pType != nullptr )
            forEachAssetPath( *pType, &component, visit );
    }

    void ComponentAssetPathUtil::forEachAssetPath( const TypeInfo& type, void* pInstance, const AssetPathVisitor& visit )
    {
        ReflectVisitParams params;
        params._bIntoValues = SW_TRUE;
        const ReflectPropertyVisitor propertyVisitor{ engine::getSubsystem<TypeRegistry>(), params }; // 필수 서비스: 리플렉션 컴포넌트가 있으면 레지스트리가 있다
        const PropertyInfo*          pTopProperty = nullptr;
        (void)propertyVisitor.visitProperties( type, pInstance, [&pTopProperty, &visit]( const ReflectVisitField& field )
        { return ComponentAssetPathUtilInternal::visitField( field, pTopProperty, visit ); } ); // 깊이 한도는 걷기가 로그를 남기고 멈춘다
    }
} // namespace sw
