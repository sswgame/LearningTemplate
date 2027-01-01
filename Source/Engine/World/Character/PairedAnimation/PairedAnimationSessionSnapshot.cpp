#include "pch.h"

#include "Engine/World/Character/PairedAnimation/PairedAnimationSessionSnapshot.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

namespace sw
{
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
        // 남은 바이트에 안 드는 역할 수 · 등록 밖 단계 · 유한하지 않은 시각은 칸 선언이 거절한다.
        PairedAnimationSessionSnapshot snapshot{};
        if ( ReplicatedLayout::readFull( reader, snapshot, nullptr ) != LayoutReadResult::Ok || reader.hasFailed() )
            return ReadResult::Invalid;
        outSnapshot = std::move( snapshot );
        return ReadResult::Read;
    }
} // namespace sw
