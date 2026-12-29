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

#if defined( SW_SHIPPING )
    #error "ArchiveTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ArchiveTestAccess @brief `Archive` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ArchiveTestAccess
    {
        static bool serializeObject( Archive& self, const void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeWriteParams& params, const SerializeContext& context )
        {
            return self.serializeObject( pInstance, typeInfo, format, params, context );
        }

        static bool deserializeObject( Archive& self, void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context )
        {
            return self.deserializeObject( pInstance, typeInfo, format, params, context );
        }

        template <typename T>
        static bool serializeObject( Archive& self, const T& instance, SerializeFormat format, const SerializeWriteParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && self.serializeObject( &instance, *pTypeInfo, format, params, context );
        }

        template <typename T>
        static bool deserializeObject( Archive& self, T& instance, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && self.deserializeObject( &instance, *pTypeInfo, format, params, context );
        }

        static void writeVarUint( Archive& self, uint64 value )
        {
            self.copyBorrowedBytes();
            self.reserveBytes( self._bytes.size() + VarIntUtil::kMaxVarUint64Bytes );
            VarIntUtil::encodeVarUint64( value, self._bytes );
            self._dataSize = self._bytes.size();
            self._offset   = self._dataSize;
        }

        static void writeVarInt( Archive& self, int64 value )
        {
            self.copyBorrowedBytes();
            self.reserveBytes( self._bytes.size() + VarIntUtil::kMaxVarUint64Bytes );
            VarIntUtil::encodeVarInt64( value, self._bytes );
            self._dataSize = self._bytes.size();
            self._offset   = self._dataSize;
        }

        static uint64 readVarUint( Archive& self ) { return self.readVarUint<uint64>(); }
        static int64  readVarInt( Archive& self ) { return self.readVarInt<int64>(); }
    };
} // namespace sw
