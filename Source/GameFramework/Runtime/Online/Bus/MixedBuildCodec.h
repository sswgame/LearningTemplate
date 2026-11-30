/**
 * @file MixedBuildCodec.h
 * @brief 배포 중에 빌드가 다른 서버가 읽는 값(서버 버스 본문, 캐시 레코드)의 자기 기술형 코덱입니다.
 * @details
 *          - 버전 머리가 기대한 버전과 다르면 거절합니다. 이관 레지스트리를 보지 않습니다(`SerializeReadOptions::versioned( …, ReadStrictness::Strict )`).
 *          - 타입에 없는 이름의 필드는 건너뛰고(한 번 경고), 타입에 있는데 읽지 못한 필드(모르는 열거자)는 거절합니다. 중첩 구조체까지 같은 정책입니다.
 *          - 읽은 값과 쓸 값이 선언된 범위(`Min`, `Max`, `MaxCount`)를 지키는지 스키마 결합형 쓰기 검사로 봅니다. A 는 `MaxCount` 를 보지 않기 때문입니다.
 *            타입에 레이아웃 스키마가 없으면 `LayoutSerializer::write` 가 이유와 함께 프로세스를 멈춥니다(대신 쓸 검사가 없습니다).
 *          영속 레코드는 이 코덱을 쓰지 않습니다. 옛 빌드가 모르는 필드를 버리고 다시 쓰면 새 빌드의 값이 지워지기 때문입니다(`ServiceRecordUtil::readDurable`).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Serialization/Serializer/BinarySerializer.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    /** @brief `MixedBuildCodec::decode` 의 결과입니다. */
    enum class [[nodiscard]] MixedBuildReadResult : uint8
    {
        Read,
        VersionMismatch,
        Unreadable,
        OutOfRange,
        Count
    };

    /** @brief `MixedBuildCodec::decode` 가 읽은 결과와 버전 머리입니다. */
    struct [[nodiscard]] MixedBuildRead
    {
        MixedBuildReadResult _result{ MixedBuildReadResult::Unreadable };
        uint32               _readVersion{ 0 }; ///< 받은 바이트의 버전 머리입니다. 머리가 없으면 0 입니다
    };
} // namespace sw

namespace sw
{
    /** @struct MixedBuildCodec @brief 혼합 빌드 사이의 A 코덱입니다. @p T 는 `REFLECT_BODY()` 와 레이아웃 스키마를 가진 타입입니다. */
    struct SW_GF_API MixedBuildCodec
    {
        /** @brief 모르는 이름만 건너뛰는 읽기 컨텍스트입니다(`setSkipUnknownProperties( true )`, `setSkipUnreadableProperties( false )`). */
        static const SerializeContext& getReadContext();

        /** @brief @p version 머리와 @p value 를 @p outBytes 에 씁니다. 범위 밖이거나 실을 수 없는 필드가 있으면 오류 로그를 남기고 false 이며 @p outBytes 는 비어 있습니다. */
        template <typename T>
        [[nodiscard]] static bool encode( const uint32 version, const T& value, vector<uint8>& outBytes )
        {
            outBytes.clear();
            BitWriter  scratch;
            const bool bInRange = LayoutSerializer::write( value, scratch );
            if ( bInRange && BinarySerializer::serialize( &value, *T::StaticType(), outBytes, SerializeWriteOptions::versioned( version ) ) )
                return true;
            outBytes.clear();
            logEncodeFailure( T::StaticType()->_fullyQualifiedName, version, bInRange );
            return false;
        }

        /** @brief @p pData 를 읽습니다. `Read` 일 때만 @p outValue 를 바꿉니다. 로그는 부르는 쪽이 정합니다(받은 바이트입니다). */
        template <typename T>
        static MixedBuildRead decode( const uint8* pData, const size_t dataSize, const uint32 expectedVersion, T& outValue )
        {
            T                   decoded{};
            const SerializeRead read = BinarySerializer::deserialize( &decoded, *T::StaticType(), pData, dataSize, SerializeReadOptions::versioned( expectedVersion, ReadStrictness::Strict ),
                                                                      getReadContext() );
            switch ( read._result )
            {
                case SerializeReadResult::Read:
                    break;
                case SerializeReadResult::VersionMismatch:
                    return { MixedBuildReadResult::VersionMismatch, read._readVersion };
                case SerializeReadResult::NotParsed:
                case SerializeReadResult::Rejected:
                    return { MixedBuildReadResult::Unreadable, read._readVersion };
            }
            BitWriter scratch;
            if ( LayoutSerializer::write( decoded, scratch ) == false )
                return { MixedBuildReadResult::OutOfRange, read._readVersion };
            outValue = std::move( decoded );
            return { MixedBuildReadResult::Read, read._readVersion };
        }

    private:
        static void logEncodeFailure( const hashed_string& typeFqn, uint32 version, bool bInRange );
    };
} // namespace sw
