#include "pch.h"

#include "Engine/Serialization/Serializer/Diff/ObjectDiffSerializer.h"

#include "Engine/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/ReflectPropertyVisitor.h"

namespace sw
{
    bool ObjectDiffSerializer::serializeDiff( vector<uint8>& outDiffBytes, const void* pCdoInstance, const void* pModifiedInstance,
                                              const TypeInfo& typeInfo, const SerializeContext& context )
    {
        if ( pCdoInstance == nullptr || pModifiedInstance == nullptr )
            return false;

        outDiffBytes.clear();
        vector<uint8> modifiedBytes;
        bool          bAllWritten = true;

        // 칸 차례(기반부터)는 걷기 한 곳이 정한다(`ReflectPropertyVisitor`) — 받는 쪽(`deserializeDiff`)이 이름 해시로 짝을 찾아 차례에 기대지 않지만, 쓰는 바이트는 바이너리 쓰기와 같은 차례다.
        const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
        (void)propertyVisitor.visitProperties( typeInfo, pModifiedInstance, [&]( const ReflectVisitConstField& field )
        {
            const PropertyInfo& prop = field._property;
            if ( PropertySerializer::shouldSerializeProperty( typeInfo, prop, context ) == false )
                return ReflectVisitFlow::Continue;
            const void* pCdoPtr        = prop.getRawPointer( pCdoInstance );
            const void* pModifiedValue = prop.getRawPointer( pModifiedInstance );
            const bool  bNoValue       = pCdoPtr == nullptr || pModifiedValue == nullptr;
            if ( prop._bIsBitField == SW_FALSE && bNoValue )
                return ReflectVisitFlow::Continue;

            if ( PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ pCdoInstance }, ObjectAddress{ pModifiedInstance }, context ) )
                return ReflectVisitFlow::Continue;

            modifiedBytes.clear();
            // 바이트로 옮기지 못한 값은 위에서 다르다고 나온다. 있으면 diff 전체가 실패다 — 그 값만 빼면 받는 쪽이 바뀐 값을 놓친다.
            if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ pModifiedInstance }, modifiedBytes, context ) == false )
            {
                SW_LOG_ERROR_ID( "ObjectDiff.CannotWrittenDiffValue", "%#::%# (%#) cannot be written to a diff: it or a value inside it has no binary, enum, struct or text handler", typeInfo._name.c_str(),
                                 prop._name.c_str(), prop._typeName.c_str() );
                bAllWritten = false;
                return ReflectVisitFlow::Stop;
            }

            const uint32 nameHash   = prop.getNameHash();
            const uint32 size       = static_cast<uint32>( modifiedBytes.size() );
            const uint8* pHashBytes = reinterpret_cast<const uint8*>( &nameHash );
            const uint8* pSizeBytes = reinterpret_cast<const uint8*>( &size );
            outDiffBytes.insert( outDiffBytes.end(), pHashBytes, pHashBytes + sizeof( uint32 ) );
            outDiffBytes.insert( outDiffBytes.end(), pSizeBytes, pSizeBytes + sizeof( uint32 ) );
            outDiffBytes.insert( outDiffBytes.end(), modifiedBytes.begin(), modifiedBytes.end() );
            return ReflectVisitFlow::Continue;
        } );

        if ( bAllWritten == false )
            outDiffBytes.clear();
        return bAllWritten;
    }

    bool ObjectDiffSerializer::deserializeDiff( void* pTargetInstance, const TypeInfo& typeInfo, const uint8* pDiffData, size_t diffSize,
                                                const SerializeContext& context )
    {
        if ( pTargetInstance == nullptr || pDiffData == nullptr )
            return false;

        size_t offset{ 0 };
        uint32 expectedIndex{ 0 }; // diff 항목도 선언 순서로 쓴다 — 다음 자리를 먼저 본다
        while ( offset + sizeof( uint32 ) * 2 <= diffSize )
        {
            uint32 nameHash{ 0 };
            uint32 payload{ 0 };
            Memory::copy( &nameHash, pDiffData + offset, sizeof( uint32 ) );
            offset += sizeof( uint32 );
            Memory::copy( &payload, pDiffData + offset, sizeof( uint32 ) );
            offset += sizeof( uint32 );
            if ( payload > diffSize - offset )
                return false;

            const PropertyListView listProp     = typeInfo.getPropertiesWithBase();
            const optional<uint32> matchedIndex = PropertySerializer::findPropertyIndexByNameHash( listProp, nameHash, expectedIndex );
            if ( matchedIndex.has_value() )
                expectedIndex = *matchedIndex + 1;
            const bool          bMatched = matchedIndex.has_value() && PropertySerializer::shouldSerializeProperty( typeInfo, listProp[*matchedIndex], context );
            const PropertyInfo* pProp    = bMatched ? &listProp[*matchedIndex] : nullptr;
            if ( pProp != nullptr )
            {
                // 값 주소가 없거나 페이로드를 끝까지 읽지 못하면 diff 가 틀린 것이다. 건너뛰지 않고 실패한다(필드 실패와 객체 실패 모두 diff 적용의 실패다).
                if ( PropertySerializer::applyPropertyBinary( *pProp, MutableObjectAddress{ pTargetInstance }, pDiffData + offset, payload, context ) != FieldReadResult::Read )
                    return false;
            }
            else
            {
                SW_LOG_WARNING_ID( "ObjectDiff.UnknownPropertyHash", "unknown property hash %#", nameHash );
                return false;
            }
            offset += payload;
        }
        return offset == diffSize;
    }

} // namespace sw
