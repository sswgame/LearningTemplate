#include "pch.h"

#include "Engine/Character/PairedAnimation/PairedAnimationSessionSnapshot.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/Serialization/Layout/ReplicatedLayout.h"

namespace sw
{
    PairedAnimationSessionSnapshot PairedAnimationSessionSnapshot::makeAtElapsedTime( const PairedAnimationDef& def, uint32 sessionID, float32 elapsedSeconds )
    {
        PairedAnimationSessionSnapshot snapshot{};
        snapshot._sessionID  = sessionID;
        snapshot._anchorTime = elapsedSeconds;
        snapshot._listRole.resize( def.getRoles().size() );
        for ( size_t roleIndex = 0; roleIndex < def.getRoles().size(); ++roleIndex )
        {
            const PairedAnimationRoleDef& roleDef = def.getRoles()[roleIndex];
            PairedAnimationRoleSnapshot&  role    = snapshot._listRole[roleIndex];
            if ( roleDef._bAnchor || roleDef._startSeconds <= elapsedSeconds )
            {
                role._stage           = PairedAnimationRoleStage::Playing;
                role._entryAnchorTime = roleDef._startSeconds;
            }
            else
            {
                role._stage = PairedAnimationRoleStage::Waiting;
            }
        }
        for ( const PairedAnimationNotifyDef& notify : def.getNotifies() )
        {
            if ( notify._time <= elapsedSeconds )
                ++snapshot._nextNotifyIndex;
        }
        return snapshot;
    }

    bool PairedAnimationSessionSnapshot::writeBytes( vector<uint8>& outBytes ) const
    {
        BitWriter writer( std::move( outBytes ) );
        kFormat.write( writer );
        const bool bWritten = ReplicatedLayout::writeFull( *this, writer );
        outBytes            = writer.releaseBytes();
        if ( bWritten == false )
            outBytes.clear();
        return bWritten;
    }

    ReadResult PairedAnimationSessionSnapshot::readBytes( const vector<uint8>& bytes, PairedAnimationSessionSnapshot& outSnapshot )
    {
        outSnapshot = PairedAnimationSessionSnapshot{};
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        // 네트 스냅샷이라 거절 로그는 받는 쪽이 남긴다. 여기서는 머리만 본다.
        if ( kFormat.check( reader ).has_value() == false )
            return ReadResult::Invalid;
        // 역할 수 상한 · 등록 밖 단계 · 유한하지 않은 시각은 칸 선언이 거절한다.
        PairedAnimationSessionSnapshot snapshot{};
        if ( ReplicatedLayout::readFull( reader, snapshot, nullptr ) != LayoutReadResult::Ok || reader.hasOverflowed() )
            return ReadResult::Invalid;
        outSnapshot = std::move( snapshot );
        return ReadResult::Read;
    }
} // namespace sw
