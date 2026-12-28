/**
 * @file NetNumberBody.h
 * @brief Foundation 넷 테스트가 쓰는 본문 · 서술자입니다. 스키마 본문(`NetMessageBodyDesc`)은 Engine 에 있어 Foundation 테스트가 쓰지 못합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Serialization/BitWriter.h"

#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/NetProtocol.h"

namespace sw::test
{
    /** @brief 수 둘을 싣는 본문입니다. 보류 테스트만 `_key` 를 씁니다. */
    struct NetNumberBody
    {
        uint64 _number{ 0 };
        uint64 _key{ 0 };

        void write( BitWriter& writer ) const
        {
            writer.writeVarUint( _number );
            writer.writeVarUint( _key );
        }
        [[nodiscard]] bool read( BitReader& reader )
        {
            _number = reader.readVarUint();
            _key    = reader.readVarUint();
            return reader.readEnd();
        }
    };

    /** @brief 본문이 `NetNumberBody` 인 메시지 서술자입니다(`NetMessageBodyDesc` 와 같은 모양). */
    template <typename TKey, uint8 Offset, NetMessageDirection Direction, NetChannelType Channel, NetChannelPolicy Policy = NetChannelPolicy::Descriptor>
    struct NetNumberMessageDesc
    {
        using Key  = TKey;
        using Body = NetNumberBody;

        static constexpr uint8               kOffset        = Offset;
        static constexpr NetMessageDirection kDirection     = Direction;
        static constexpr NetChannelType      kChannel       = Channel;
        static constexpr NetChannelPolicy    kChannelPolicy = Policy;

        static uint32             getBodyRevision() { return 1u; }
        [[nodiscard]] static bool writeBody( const Body& body, BitWriter& writer )
        {
            body.write( writer );
            return true;
        }
        [[nodiscard]] static bool readBody( BitReader& reader, Body& outBody ) { return outBody.read( reader ); }
    };
} // namespace sw::test
