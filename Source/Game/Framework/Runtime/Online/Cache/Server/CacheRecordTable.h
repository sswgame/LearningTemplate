/**
 * @file CacheRecordTable.h
 * @brief 휘발 저장소 값의 형식입니다. 서비스는 이 형식으로만 값을 짓고 읽는다(`CacheValue` 바이트는 비공개 — 저장소 레코드 표 `ServiceRecordTable` 과 같은 규칙).
 * @details - `CacheRecordTable<T>`: `REFLECT` 레코드 하나(레이아웃 스키마가 있는 형식). 쓰기는 판 머리 + 자기 기술형, 읽기는 빌드가 섞인 서버끼리의 읽기
 *            (`MixedBuildCodec` — 다른 판 · 읽지 못한 아는 칸은 없는 것). 다시 만들 수 있는 캐시라 깨진 값은 없는 것으로 보고 로그를 남기지 않는다(`ServiceRecordUtil::readCache`).
 *          - 레코드가 아닌 값(id · 있음 표시 · 정수 셈)은 `CacheValue::makeID` · `readID` · `makeMarker` · `readCounter` 가 맡는다(ICacheStore.h).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUtil.h"

#include <utility>

namespace sw
{
    /** @class CacheRecordTable @brief 휘발 저장소에 레코드 형식 @p TRecord 하나를 싣는 값의 형식입니다(키 공간 하나). */
    template <typename TRecord>
    class CacheRecordTable
    {
    public:
        /** @brief 레코드를 값으로 짓습니다. 쓰지 못하면(선언 범위 밖) 오류 로그를 남기고 false 입니다 — 그 쓰기는 맡기지 않는다. */
        [[nodiscard]] bool makeValue( const TRecord& record, CacheValue& outValue ) const
        {
            static_assert( ServiceRecordUtil::kMaxEncodedSize == static_cast<size_t>( ICacheStore::kMaxValueSize ), "a record the encoder accepts must fit a cache value" );
            SecretBytes bytes;
            if ( ServiceRecordUtil::encode( record, bytes ) == false )
                return false;
            outValue = CacheValue{ std::move( bytes ) };
            return true;
        }
        /** @brief 답의 값을 읽습니다. 없거나 다른 판 · 깨진 값이면 false 이고 @p outRecord 는 그대로입니다(캐시 — 다시 만든다). */
        [[nodiscard]] bool decode( const CacheReply& reply, TRecord& outRecord ) const
        {
            return reply._result == ServiceStoreResult::Ok && ServiceRecordUtil::readCache( reply._value.data(), reply._value.size(), outRecord );
        }
        /** @brief 앞서 읽은 값(`CacheValue::of`)을 읽습니다 — 읽고 고쳐 쓰는 갱신(`CacheRecordUpdater`)이 쓴다. */
        [[nodiscard]] bool decode( const CacheValue& value, TRecord& outRecord ) const
        {
            return value.empty() == false && ServiceRecordUtil::readCache( value._bytes.reveal().data(), value._bytes.size(), outRecord );
        }
    };
} // namespace sw
