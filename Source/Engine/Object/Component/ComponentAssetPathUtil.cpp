#include "pch.h"

#include "Engine/Object/Component/ComponentAssetPathUtil.h"

#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Serialization/Reference/AssetRefBase.h"
#include "Engine/Serialization/Reference/DataPath.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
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
                static const hashed_string s_dataPathType( "DataPath" );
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

            /** @brief 값 하나(@p pValue, 형식 @p typeName · @p facts)를 돈다 — 경로 칸(@p bAssetPath)이면 그 값, 아니면 구조체 안으로 내려간다. */
            static void visitValue( void* pValue, const hashed_string& typeName, const ReflectValueFacts& facts, bool bAssetPath, const PropertyInfo& topProperty, const AssetPathVisitor& visit )
            {
                if ( pValue == nullptr )
                    return;
                if ( bAssetPath )
                {
                    const optional<AssetPathValueKind> kind = findValueKind( typeName );
                    if ( kind.has_value() )
                        visit( AssetPathValue{ pValue, *kind, &topProperty } );
                    return;
                }
                const TypeInfo* const pNested = facts.findStructType();
                if ( pNested != nullptr )
                    visitObject( *pNested, pValue, &topProperty, visit );
            }

            /** @brief @p type 인스턴스 @p pInstance 의 칸마다 돈다. @p pTopProperty 가 nullptr 이면 이 인스턴스가 컴포넌트다(칸 자신이 맨 위 칸). */
            static void visitObject( const TypeInfo& type, void* pInstance, const PropertyInfo* pTopProperty, const AssetPathVisitor& visit )
            {
                const TypeRegistry& registry = engine::getSubsystem<TypeRegistry>(); // 필수 서비스: 리플렉션 컴포넌트가 있으면 레지스트리가 있다
                type.forEachProperty( [pInstance, pTopProperty, &visit, &registry]( const PropertyInfo& prop )
                {
                    if ( prop._bIsBitField == SW_TRUE || prop.hasValueAccessor() )
                        return; // 비트필드는 경로가 아니고, 접근자 칸은 값이 객체 밖이라 주소로 고칠 수 없다
                    const PropertyInfo& topProperty = pTopProperty != nullptr ? *pTopProperty : prop;
                    const bool          bAssetPath  = prop._metadata->_bAssetPath == SW_TRUE;
                    void* const         pValue      = prop.getValuePointer<void>( pInstance );
                    if ( prop._bIsContainer == SW_FALSE )
                    {
                        visitValue( pValue, prop._typeName, prop.resolveValueFacts( registry ), bAssetPath, topProperty, visit );
                        return;
                    }
                    const ISequenceContainerWrapper* const pSequence = prop.hasContainerWrapper() ? prop._containerWrapper->asSequence() : nullptr;
                    const bool                             bNoList   = pSequence == nullptr || pValue == nullptr;
                    if ( bNoList || pSequence->allowsInPlaceElementWrite() == false )
                        return;
                    const ReflectValueFacts elementFacts = prop.resolveElementFacts( registry ); // 칸마다 한 번
                    for ( size_t index = 0; index < pSequence->getSize( pValue ); ++index )
                    {
                        visitValue( pSequence->getElement( pValue, index ), prop._elementTypeName, elementFacts, bAssetPath, topProperty, visit );
                    }
                }, true ); // 상속 칸도 — 기반 타입의 경로 칸이 빠지지 않게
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
        ComponentAssetPathUtilInternal::visitObject( type, pInstance, nullptr, visit );
    }
} // namespace sw
