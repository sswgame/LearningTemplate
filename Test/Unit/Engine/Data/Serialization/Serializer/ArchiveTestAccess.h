/**
 * @file ArchiveTestAccess.h
 * @brief 테스트가 `Archive` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Serialization/VarIntUtil.h"

#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ArchiveTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ArchiveTestAccess @brief `Archive` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ArchiveTestAccess
    {
        static constexpr const utf8* kSerializeObject = "serializeObject";
        static constexpr const utf8* kDeserializeObject = "deserializeObject";
        static constexpr const utf8* kCopyBorrowedBytes = "copyBorrowedBytes";
        static constexpr const utf8* kReserveBytes = "reserveBytes";
        static constexpr const utf8* kBytesField = "_bytes";
        static constexpr const utf8* kDataSizeField = "_dataSize";
        static constexpr const utf8* kOffsetField = "_offset";

        static bool serializeObject( Archive& self, const void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeWriteParams& params, const SerializeContext& context )
        {
            return test::ReflectedMethod<bool( const void*, const TypeInfo&, SerializeFormat, const SerializeWriteParams&, const SerializeContext& )>::call( self, kSerializeObject, pInstance, typeInfo, format, params, context );
        }

        static bool deserializeObject( Archive& self, void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context )
        {
            return test::ReflectedMethod<bool( void*, const TypeInfo&, SerializeFormat, const SerializeReadParams&, const SerializeContext& )>::call( self, kDeserializeObject, pInstance, typeInfo, format, params, context );
        }

        template <typename T>
        static bool serializeObject( Archive& self, const T& instance, SerializeFormat format, const SerializeWriteParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && test::ReflectedMethod<bool( const void*, const TypeInfo&, SerializeFormat, const SerializeWriteParams&, const SerializeContext& )>::call( self, kSerializeObject, &instance, *pTypeInfo, format, params, context );
        }

        template <typename T>
        static bool deserializeObject( Archive& self, T& instance, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && test::ReflectedMethod<bool( void*, const TypeInfo&, SerializeFormat, const SerializeReadParams&, const SerializeContext& )>::call( self, kDeserializeObject, &instance, *pTypeInfo, format, params, context );
        }

        static void writeVarUint( Archive& self, uint64 value )
        {
            test::ReflectedMethod<void()>::call( self, kCopyBorrowedBytes );
            test::ReflectedMethod<void( size_t )>::call( self, kReserveBytes, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ).size() + VarIntUtil::kMaxVarUint64Bytes );
            VarIntUtil::encodeVarUint64( value, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ) );
            test::ReflectedFieldRead::write<uint64>( self, kDataSizeField, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ).size() );
            test::ReflectedFieldRead::write<uint64>( self, kOffsetField, test::ReflectedFieldRead::read<uint64>( self, kDataSizeField ) );
        }

        static void writeVarInt( Archive& self, int64 value )
        {
            test::ReflectedMethod<void()>::call( self, kCopyBorrowedBytes );
            test::ReflectedMethod<void( size_t )>::call( self, kReserveBytes, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ).size() + VarIntUtil::kMaxVarUint64Bytes );
            VarIntUtil::encodeVarInt64( value, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ) );
            test::ReflectedFieldRead::write<uint64>( self, kDataSizeField, test::ReflectedFieldRead::edit<vector<uint8>>( self, kBytesField ).size() );
            test::ReflectedFieldRead::write<uint64>( self, kOffsetField, test::ReflectedFieldRead::read<uint64>( self, kDataSizeField ) );
        }

        static uint64 readVarUint( Archive& self ) { return self.readVarUint<uint64>(); }
        static int64  readVarInt( Archive& self ) { return self.readVarInt<int64>(); }
    };
} // namespace sw
