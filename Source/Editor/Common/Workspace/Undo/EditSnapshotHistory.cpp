#include "pch.h"

#include "Editor/Common/Workspace/Undo/EditSnapshotHistory.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"

namespace sw::editor
{
    uint64 EditSnapshotBytes::measureReflected( const TypeInfo& type, const void* pInstance )
    {
        // 바이너리 직렬화 크기는 글 · 원소 · 중첩 값의 양을 따라간다. 단계마다 한 번(끄는 구간이면 놓을 때 한 번)이라 찍기(사본)와 같은 차수다.
        vector<uint8> buffer;
        if ( BinarySerializer::serialize( pInstance, type, buffer ) == false )
            return 0; // 직렬화가 까닭을 오류로 남겼다
        return static_cast<uint64>( buffer.size() );
    }
} // namespace sw::editor
