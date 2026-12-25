#include "pch.h"

#include "Engine/Data/Content/AssetGUID.h"

#include "Core/Base/CharUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct AssetGUIDInternal
        {
            /** @brief 이름 기반 GUID 아래 반쪽의 첫 상태입니다(파이썬 `asset_guid.py` 와 같은 값). */
            static constexpr uint64 kLowHalfState = Hash::kSeed64 ^ RandomMix::kGoldenRatio64;

            /**
             * @brief 이름의 ASCII 소문자 바이트를 FNV-1a 64 상태 @p state 에 길이 없이 잇습니다.
             * @details 이름공간 글 뒤에 이름을 이으면 이은 글 하나의 해시와 같다. 이름공간 글은 길이가 고정(GUID 32 자)이라 경계가 섞이지 않고, 값은 파이썬 도구 ·
             *          `.meta` 의 산출물 표와 같아야 해서 길이를 넣지 않는다.
             */
            static uint64 hashCombineName( const uint64 state, const string_view name )
            {
                Hasher hasher{ state };
                for ( const utf8 ch : name )
                {
                    const uint8 lower = static_cast<uint8>( CharUtil::toLower( ch ) );
                    hasher.add( &lower, 1 );
                }
                return hasher.finish();
            }
        };
    } // namespace

    AssetGUID AssetGUID::fromName( string_view name )
    {
        // 두 반쪽은 첫 상태가 다른 FNV-1a 64 를 섞은 값이다. 같은 이름이면 같고, 다른 이름이 128 비트 모두 겹칠 일은 없다(색인이 겹친 GUID 를 결함으로 잡는다).
        using Internal = AssetGUIDInternal;
        return fromNameHash( Internal::hashCombineName( Hash::kSeed64, name ), Internal::hashCombineName( Internal::kLowHalfState, name ) );
    }

    AssetGUID AssetGUID::fromName( const AssetGUID& nameSpace, string_view name )
    {
        // 이름공간 글 표기 뒤에 이름을 이어 섞는다 — 이은 글 하나의 해시와 같은 값이다(글을 잇지 않는다).
        using Internal     = AssetGUIDInternal;
        const string space = nameSpace.toString();
        return fromNameHash( Internal::hashCombineName( Internal::hashCombineName( Hash::kSeed64, space ), name ),
                             Internal::hashCombineName( Internal::hashCombineName( Internal::kLowHalfState, space ), name ) );
    }

    AssetGUID AssetGUID::fromNameHash( uint64 highHash, uint64 lowHash )
    {
        const GUID guid{ RandomMix::mix64( highHash ), RandomMix::mix64( lowHash ) };
        return guid.isValid() ? AssetGUID{
                                    guid
        }
                              : AssetGUID{ GUID{ 0, RandomMix::kGoldenRatio64 } };
    }

    optional<AssetGUID> AssetGUID::tryParse( string_view text )
    {
        const optional<GUID> guid = GUID::tryParse( text );
        if ( guid.has_value() == false || guid->isValid() == false )
            return nullopt;
        return AssetGUID{ *guid };
    }
} // namespace sw
