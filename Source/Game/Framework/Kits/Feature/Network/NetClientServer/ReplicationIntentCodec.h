/**
 * @file ReplicationIntentCodec.h
 * @brief 의도 입력 바이트의 꼴입니다. 클라이언트(`ReplicationClient::sendIntent`)가 쓰고 서버(`ReplicationServer::popIntent`)가 읽는 꼴을 한 형식에 둔다 — 모듈 안에서만 쓴다(내보내지 않는다).
 * @details 꼴은 `ControlIntent`, 주장 수(varuint, `NetClientServerMessage::kMaxClaimsPerIntent` 이하), 주장(`MeleeHitClaim`)들, 폰 복제 객체 id(varuint) 차례다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Character/Hit/MeleeSweepHistory.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/NetSnapshot.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 의도 입력 바이트를 쓰고 읽습니다. */
    struct ReplicationIntentCodec
    {
        /** @brief 읽기의 결과입니다. 서버가 깨진 갈래마다 다른 경고를 남긴다. */
        ENUM()
        enum class ReadResult : uint8
        {
            Ok,
            BadIntent, ///< 의도 본문이 깨졌다
            BadClaims, ///< 주장 수가 상한을 넘거나, 주장 · 폰 id 가 깨졌다
        };

        /** @brief 의도 · 주장 · 폰 id 를 씁니다. 의도를 쓸 수 없으면 false 입니다. 주장 수 상한은 부르는 쪽이 먼저 본다. */
        [[nodiscard]] static bool write( BitWriter& writer, const ControlIntent& intent, vector_reference<const MeleeHitClaim> listClaim, uint32 pawnNetObjectID )
        {
            if ( intent.write( writer ) == false )
                return false;
            writer.writeVarUint( listClaim.size() );
            for ( const MeleeHitClaim& claim : listClaim )
            {
                claim.write( writer );
            }
            writer.writeVarUint( pawnNetObjectID );
            return true;
        }

        /**
         * @brief 의도 · 주장 · 폰 id 를 읽습니다. 실패하면 @p outListClaim 을 비운다(반쯤 읽은 주장을 남기지 않는다).
         * @param outClaimCount 받은 주장 수(경고 줄에 쓴다)
         */
        [[nodiscard]] static ReadResult read( BitReader& reader, ControlIntent& outIntent, vector<MeleeHitClaim>& outListClaim, uint32& outClaimCount, uint32& outPawnNetObjectID )
        {
            outListClaim.clear();
            outClaimCount      = 0;
            outPawnNetObjectID = 0;
            if ( outIntent.read( reader ) == false )
                return ReadResult::BadIntent;
            outClaimCount  = reader.readVarUint<uint32>();
            bool bClaimsOk = reader.hasFailed() == false && outClaimCount <= static_cast<uint32>( NetClientServerMessage::kMaxClaimsPerIntent );
            for ( uint32 claimIndex = 0; bClaimsOk && claimIndex < outClaimCount; ++claimIndex )
            {
                MeleeHitClaim claim;
                bClaimsOk = MeleeHitClaim::read( reader, claim );
                if ( bClaimsOk )
                    outListClaim.push_back( claim );
            }
            outPawnNetObjectID = bClaimsOk ? reader.readVarUint<uint32>() : 0u;
            if ( bClaimsOk && reader.hasFailed() == false )
                return ReadResult::Ok;
            outListClaim.clear();
            return ReadResult::BadClaims;
        }
    };
} // namespace sw
