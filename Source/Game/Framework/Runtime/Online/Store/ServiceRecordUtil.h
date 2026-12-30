/**
 * @file ServiceRecordUtil.h
 * @brief 저장소 레코드 값(`ServiceRecord::_bytes`)을 `REFLECT` 타입 하나에서 읽고 씁니다. 형식은 버전 헤더가 붙은 자기 기술형(A, `BinarySerializer`)입니다.
 * @details 저장소 레코드는 쓴 빌드와 다른 빌드가 읽으므로 스키마 결합형을 쓰지 않습니다.
 *          판은 레코드 타입 한 곳이다 — `REFLECT( Version = N )`(없으면 0, `TypeMetadata::getVersion`). 호출부가 판 상수를 따로 넘기지 않는다(그릇마다 판을 두면
 *          같은 타입을 싣는 두 곳이 판을 따로 올려 한쪽이 옛 판을 새 판으로 읽는다).
 *          A 는 필드를 이름으로 짝짓습니다. 필드를 더하면 옛 레코드의 그 필드는 타입의 기본값으로 채워집니다. 필드를 빼면 옛 레코드에 남은 그 필드는 이 빌드가 모르는 칸이 되고,
 *          영속 레코드는 그 칸을 들어(`_unknownProperties`) 다시 쓸 때 그대로 싣는다 — 판을 올리지 않아도 읽힌다. 칸의 뜻을 바꿀 때만 판을 올리고,
 *          옛 판 레코드는 그 타입에 등록한 패치 사슬(`FormatUpgradeStep::makeTypePatch` — 상태 바이트의 `StateIO::reflected` 와 같은 사슬)이 올린 뒤 읽는다.
 *          패치는 옛 모양 타입에서 새 모양 타입으로 옮기는 함수 하나로 쓴다(`upgradeRecordBody`). 단계가 빠졌거나 새 판(내리기)이면 손상이다.
 *          못 읽은 레코드를 어떻게 할지는 레코드마다 손으로 정하지 않고 읽기 함수가 정합니다. 영속 레코드는 `readDurable` 로 읽어 손상이면
 *          오류 로그를 남기고 호출부가 실패를 돌려줍니다. 다시 만들 수 있는 캐시는 `readCache` 로 읽어 없는 것으로 봅니다(판이 다르면 사슬 없이 버리고 다시 만든다).
 *          캐시는 배포 중에 빌드가 다른 서버가 읽으므로 서버 버스와 같은 읽기(`MixedBuildCodec::decode`)입니다. 버전이 같으면 모르는 이름의 필드는 건너뛰고,
 *          읽지 못한 아는 필드(모르는 열거자)와 다른 버전은 없는 것으로 봅니다. 영속 레코드는 옛 빌드가 모르는 필드를 버리고 다시 쓰면 새 빌드의 값이 지워지므로
 *          레코드가 모르는 칸을 든다: 영속 레코드 타입은 `ServiceRecordUnknownFields _unknownProperties{};`(PROPERTY 가 아닌 칸)를 가져야 하고(`readDurable` 의 static_assert),
 *          `readDurable` 이 같은 버전의 모르는 칸을 거기 담고 `encode` 가 그대로 다시 싣는다. 레코드를 복사해 고쳐 쓰는 서비스 코드는 손대지 않아도 칸이 따라간다.
 *          A 는 `MaxCount` 를 보지 않으므로 쓰기와 두 읽기는 레이아웃 스키마가 있는 타입이면 언제나 선언된 범위(`Min`, `Max`, `MaxCount`)도 확인합니다.
 *          코덱이 없는 타입(지역 목록 같은 문자열 목록)은 서비스가 쓰기 때와 같은 규칙으로 확인합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    /** @brief 저장소 레코드 값의 A 코덱입니다. @p T 는 `REFLECT_BODY()` 를 가진 타입이고 판은 그 타입의 `REFLECT( Version )` 입니다. */
    struct ServiceRecordUtil
    {
        /** @brief @p T 가 모르는 칸을 드는 레코드(`ServiceRecordUnknownFields _unknownProperties`)이면 true 입니다. */
        template <typename T, typename = void>
        struct KeepsUnknown : std::false_type
        {
        };

        template <typename T>
        struct KeepsUnknown<T, std::void_t<decltype( std::declval<T&>()._unknownProperties )>>
            : std::is_same<decltype( std::declval<T&>()._unknownProperties ), ServiceRecordUnknownFields>
        {
        };

        static_assert( static_cast<size_t>( OnlineLimit::kMaxRecordSize ) <= BinarySerializer::kMaxSecretObjectSize,
                       "a record patch writes the new body into a secret archive - every record must fit its object limit" );

        /**
         * @brief 판 머리와 @p record 를 @p outBytes 에 씁니다. 못 쓰면 오류 로그를 남기고 false 이며 @p outBytes 는 비어 있습니다.
         * @details 읽기(`readDurable`)가 거절할 레코드는 쓰지 않습니다. 실을 수 없는 필드가 있거나, 코덱이 있는 타입인데 선언된 범위를 벗어나거나, 읽기 검사가 오류를 적거나,
         *          `OnlineLimit::kMaxRecordSize` 를 넘으면 실패입니다. 쓰고 나서 읽지 못하는 영속 레코드는 손상과 구별되지 않기 때문입니다. false 를 받은 호출부는 저장소 작업을 하지 않고 요청을 실패로 돌려줍니다.
         *          계정 레코드의 비밀번호 해시 · 세션 토큰 요약(`Secret32`)이 지나가므로 쓰는 길은 지우는 블록(`BinarySerializer::serializeSecret`)이다.
         */
        template <typename T>
        [[nodiscard]] static bool encode( const T& record, SecretBytes& outBytes )
        {
            const uint32 version = getVersion<T>();
            outBytes.secureZero();
            const bool       bInRange = isWithinDeclaredRange( record );
            const bool       bValid   = PropertyConstraints::isEveryReadValueAccepted( *T::StaticType(), ObjectAddress{ &record } ); // 읽기 끝이 손상으로 볼 레코드는 쓰지 않는다
            constexpr size_t kMaxSize = static_cast<size_t>( OnlineLimit::kMaxRecordSize );
            bool             bWritten = false;
            // 모르는 칸을 드는 레코드는 읽을 때 담은 칸을 받은 그대로 뒤에 싣는다(옛 빌드가 고쳐 써도 새 빌드의 값이 남는다).
            if constexpr ( KeepsUnknown<T>::value )
            {
                bWritten = bInRange && bValid &&
                           BinarySerializer::serializeSecret( &record, *T::StaticType(), kMaxSize, outBytes, SerializeWriteParams::versioned( version ).withUnknown( record._unknownProperties._listValue ), getContext() );
            }
            else
            {
                bWritten = bInRange && bValid && BinarySerializer::serializeSecret( &record, *T::StaticType(), kMaxSize, outBytes, SerializeWriteParams::versioned( version ), getContext() );
            }
            if ( bWritten )
                return true;
            outBytes.secureZero();
            SW_LOG_ERROR_ID( "ServiceRecordUtil.RecordVersionNotWritten", "record %# (version %#) is not written: %#", T::StaticType()->_fullyQualifiedName.c_str(), version,
                             bInRange == false ? "a value is out of its declared range" : bValid == false ? "its ReadValidate check reports an error"
                                                                                                          : "the binary writer refused it (logged above)" );
            return false;
        }

        /**
         * @brief 영속 레코드(@p key)를 읽습니다. 못 읽으면 손상이므로 오류 로그를 남기고 false 이며 @p outRecord 는 그대로입니다.
         * @details 옛 판이면 그 타입의 패치 사슬(`FormatUpgradeStep::makeTypePatch`)로 올린 뒤 읽는다. 지금 판이면 이 빌드가 모르는 칸을 거절하지 않고 `outRecord._unknownProperties` 에 담는다
         *          (`encode` 가 다시 싣는다). 아는 칸을 읽지 못했거나(모르는 열거자) 선언된 범위를 벗어나거나, 읽기 검사(`REFLECT( ReadValidate )`, 값으로 든 구조체까지)가
         *          오류를 적었거나, 새 판 · 단계가 빠진 옛 판이면 손상이다. 읽기 검사는 이진 읽기의 공통 끝이 부른다 — 와이어 읽기(`LayoutSerializer::read`)와 같은 규칙이 저장소 바이트에도 걸린다.
         *          false 를 받은 호출부는 레코드를 건너뛰지 않고 요청을 실패로 돌려줍니다.
         */
        template <typename T>
        [[nodiscard]] static bool readDurable( const string_view key, const vector<uint8>& bytes, T& outRecord )
        {
            static_assert( KeepsUnknown<T>::value,
                           "a durable record keeps the fields this build does not know - add `ServiceRecordUnknownFields _unknownProperties{};` (not a PROPERTY) to the record type" );
            const uint32         version = getVersion<T>();
            SecretBytes          upgraded; // 올린 사본도 원본과 같은 비밀을 싣는다
            const vector<uint8>* pBytes        = &bytes;
            uint32               readVersion   = 0;
            const bool           bOtherVersion = readVersionHeader( bytes, readVersion ) && readVersion != version;
            if ( bOtherVersion && upgradeRecord( *T::StaticType(), bytes, readVersion, version, upgraded ) )
                pBytes = &upgraded.reveal();
            T decoded;
            if ( readKeepingUnknown( *pBytes, version, decoded, decoded._unknownProperties._listValue ) ) // 읽기 검사는 이진 읽기 끝이 부른다(`PropertyConstraints::isReadAccepted`)
            {
                outRecord = std::move( decoded );
                return true;
            }
            SW_LOG_ERROR_ID( "ServiceRecordUtil.DurableRecordVersionBytes", "durable record %# (%#, version %#, %# bytes) is corrupt", string( key ).c_str(), T::StaticType()->_fullyQualifiedName.c_str(), version,
                             static_cast<uint64>( bytes.size() ) );
            return false;
        }

        /** @brief 다시 만들 수 있는 캐시 레코드를 읽습니다(혼합 빌드 읽기). 못 읽으면 없는 것으로 보고 false 이며 @p outRecord 는 그대로입니다. 로그는 남기지 않습니다. */
        template <typename T>
        [[nodiscard]] static bool readCache( const uint8* pBytes, size_t size, T& outRecord )
        {
            return MixedBuildCodec::decode( pBytes, size, getVersion<T>(), outRecord )._result == ServerBusReadResult::Read;
        }

        /**
         * @brief 레코드 패치 한 단계의 본문입니다 — 옛 판 본문을 옛 모양 타입 @p TOld 로 읽어 @p Convert 로 새 모양 @p TNew 에 옮겨 씁니다. `FormatUpgradeStep::makeTypePatch` 에 넘깁니다.
         * @details 옛 모양 타입은 그 판의 칸을 그대로 든 `REFLECT` 타입이다(ezEngine GraphPatch 가 옛 그래프를 고치는 것을 타입 둘 사이의 함수로 둔 자리).
         *          옛 본문에 옛 모양이 모르는 칸이 있으면(그 판을 쓴 빌드의 칸 — 패치가 잃는다) 실패다.
         */
        template <typename TOld, typename TNew, bool ( *Convert )( const TOld&, TNew& )>
        [[nodiscard]] static bool upgradeRecordBody( Archive& inOldBody, Archive& outNewBody )
        {
            const uint64              size  = inOldBody.getRemainingBytes();
            const uint8*              pData = inOldBody.readBytesView( size );
            TOld                      oldRecord{};
            vector<SchemaOrphanValue> listOrphan;
            const bool                bRecordRead =
                pData != nullptr && BinarySerializer::deserialize( &oldRecord, *TOld::StaticType(), pData, static_cast<size_t>( size ), SerializeReadParams::soft( listOrphan ), getContext() )._result == SerializeReadResult::Read;
            if ( bRecordRead == false || listOrphan.empty() == false )
                return false;
            TNew newRecord{};
            if ( Convert( oldRecord, newRecord ) == false )
                return false;
            // 사슬이 주는 새 본문은 비밀 아카이브라 쓰기가 지우는 블록을 거친다(`BinarySerializer::serialize( …, Archive& )`)
            return BinarySerializer::serialize( &newRecord, *TNew::StaticType(), outNewBody, {}, getContext() );
        }

    private:
        /** @brief 레코드를 쓰고 읽는 문맥입니다. 레코드는 상태라 `RuntimeState` 칸도 싣는다(저작 목적은 그 칸을 조용히 뺀다). */
        static const SerializeContext& getContext() { return SerializeContext::getDefault( SerializePurpose::Snapshot ); }

        /** @brief 레코드 머리의 판을 읽습니다(`SerializeWriteParams::versioned` 가 쓴 머리와 같은 배치). 머리가 잘렸으면 false 입니다. */
        static bool readVersionHeader( const vector<uint8>& bytes, uint32& outVersion )
        {
            if ( bytes.size() < sizeof( uint32 ) )
                return false;
            Memory::copy( &outVersion, bytes.data(), sizeof( uint32 ) );
            return true;
        }

        /** @brief 레코드 머리의 버전이 @p version 이면 true 입니다. */
        static bool isVersion( const vector<uint8>& bytes, const uint32 version )
        {
            uint32 readVersion = 0;
            return readVersionHeader( bytes, readVersion ) && readVersion == version;
        }

        /**
         * @brief 판 @p fromVersion 레코드 @p bytes 를 타입 @p type 의 패치 사슬로 판 @p toVersion 까지 올려 @p outBytes(머리 포함)에 담습니다.
         * @return 단계가 빠졌거나 실패했거나 새 판이면(사슬이 오류를 남긴다) false 입니다.
         * @details 본문 사본 · 머리를 붙인 사본은 다 쓴 뒤 지운다. 사슬 단계는 새 본문을 비밀 아카이브에 쓰고 옛 본문을 지운 뒤 바꾼다(`FormatUpgradeStep::runStep`).
         */
        static bool upgradeRecord( const TypeInfo& type, const vector<uint8>& bytes, const uint32 fromVersion, const uint32 toVersion, SecretBytes& outBytes )
        {
            vector<uint8>              body( bytes.begin() + sizeof( uint32 ), bytes.end() );
            FormatUpgradeStep::Payload payload   = FormatUpgradeStep::Payload::forReflectedType( body );
            const bool                 bUpgraded = FormatUpgradeStep::upgrade( type._fullyQualifiedName.c_str(), fromVersion, toVersion, payload );
            if ( bUpgraded )
            {
                vector<uint8> recordBytes( sizeof( uint32 ) + body.size() );
                Memory::copy( recordBytes.data(), &toVersion, sizeof( uint32 ) );
                if ( body.empty() == false )
                    Memory::copy( recordBytes.data() + sizeof( uint32 ), body.data(), body.size() );
                outBytes = SecretBytes( recordBytes.data(), recordBytes.size() );
                Memory::secureZero( recordBytes.data(), recordBytes.size() );
            }
            Memory::secureZero( body.data(), body.size() );
            return bUpgraded;
        }

        /** @brief 버전 머리가 @p version 과 같고, 아는 칸을 모두 읽었고, 선언된 범위 안이면 true 입니다. 모르는 칸(이름이 빈 orphan)은 @p outListUnknown 에 담습니다. */
        template <typename T>
        [[nodiscard]] static bool readKeepingUnknown( const vector<uint8>& bytes, const uint32 version, T& outRecord, vector<SchemaOrphanValue>& outListUnknown )
        {
            constexpr size_t kVersionSize = sizeof( uint32 );
            if ( bytes.size() <= kVersionSize || isVersion( bytes, version ) == false )
                return false;
            const SerializeReadResult result = BinarySerializer::deserialize( &outRecord, *T::StaticType(), bytes.data() + kVersionSize, bytes.size() - kVersionSize, SerializeReadParams::soft( outListUnknown ), getContext() )._result;
            if ( result != SerializeReadResult::Read )
                return false;
            // 이름이 있는 orphan 은 이 빌드가 아는 칸인데 읽지 못한 것이다(모르는 열거자) — 담아 다시 쓰면 그 칸의 제 값이 사라진다. 손상으로 본다.
            for ( const SchemaOrphanValue& orphan : outListUnknown )
            {
                if ( orphan._name.empty() == false )
                    return false;
            }
            return isWithinDeclaredRange( outRecord );
        }

        /** @brief 레이아웃 스키마가 있는 타입이면 선언된 범위(`Min`, `Max`, `MaxCount`) 안인가입니다. 코덱이 없는 타입은 서비스가 확인하므로 true 입니다. */
        template <typename T>
        [[nodiscard]] static bool isWithinDeclaredRange( const T& record )
        {
            if ( LayoutSerializer::findSchema<T>().has_value() == false )
                return true;
            // 범위 확인은 레이아웃 스키마의 쓰기 검사가 맡으므로 범위의 원본은 PROPERTY 선언 하나다
            BitWriter scratch = BitWriter::makeSecret(); // 쓰기(`encode`)와 읽기가 같이 쓴다. 계정 레코드의 비밀이 지나가므로 지우는 그릇이다
            return LayoutSerializer::write( record, scratch );
        }

        /** @brief @p T 의 레코드 판입니다(`REFLECT( Version = N )`, 없으면 0). */
        template <typename T>
        [[nodiscard]] static uint32 getVersion()
        {
            return T::StaticType()->_metadata->getVersion();
        }
    };
} // namespace sw
