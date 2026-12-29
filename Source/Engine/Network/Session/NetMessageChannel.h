/**
 * @file NetMessageChannel.h
 * @brief 스키마 결합형 메시지를 넷 채널에 싣는 등록 창구입니다 — 등록한 타입의 스키마 해시가 핸드셰이크 버전에 섞이고, 확인을 마친 채널 안에서는 본문만 보냅니다.
 * @details - 등록(`registerMessage<T>( type )`)이 (종류 바이트, `LayoutSerializer::getSchemaHash<T>`) 를 모으고, 봉인(`seal`)이 그 목록을 호스트 설정의 와이어 버전에
 *            섞은 설정을 돌려준다. 배치가 다른 빌드는 핸드셰이크에서 `VersionMismatch` 로 먼저 거절된다 — 메시지마다 싣던 스키마 해시 8 바이트가 빠진다.
 *          - 섞는 일을 따로 부를 자리가 없다: 본문만 쓰고 읽는 길(`writeMessage` · `readMessage`)은 봉인한 채널에만 열리고, 봉인이 내준 설정만 그 해시를 가진다.
 *            봉인 뒤의 등록과 등록하지 않은 종류 · 타입의 쓰기는 오류다(거절 · 오류 로그). 머리 없는 바이트를 만드는 길은 이 클래스와 게임 넷 메시지 본문(`NetMessageBodyCodec` — 라우터가 표 판을 맞춘 뒤에만 넘긴다)뿐이다(`LayoutSerializer` 의 friend).
 *          - 연결 하나에 쓰는 채널 하나다. 같은 호스트에 그 설정으로 붙은 상대끼리만 본문을 주고받는다.
 *          - 복제 타입(`registerReplicatedType<T>( type )`)은 `PROPERTY( Replicated )` 칸의 복제 스키마 해시(`ReplicatedLayout`)를 같은 목록에 싣는다 —
 *            칸 순서 · 범위가 다른 빌드는 핸드셰이크에서 `VersionMismatch` 다(Iris 프로토콜 해시 · 유니티 고스트 모음 해시 자리). 메시지 종류와 씬 오브젝트 타입은 다른 이름공간이라
 *            같은 번호여도 겹치지 않는다. 게임은 표를 통째로 올린다(`registerReplicatedTypes( MyTypes{} )`). 전역 세션은 봉인 대신 `computeSchemaHash` 를 `NetSessionSubsystem::combineWireContent` 에 넘긴다(섞는 함수는 그 하나다).
 * @code
 *     NetMessageChannel channel;
 *     if ( channel.registerMessage<MechArenaSnapshot>( kMechSnapshotType ) == false ) return false;
 *     NetEndpointDesc hostSettings;
 *     if ( channel.seal( baseSettings, hostSettings ) == false ) return false;
 *     if ( host.initialize( &transport, hostSettings ) == false ) return false; // 핸드셰이크가 스키마를 확인한다
 *     (void)channel.writeMessage( kMechSnapshotType, snapshot, writer ); // 본문만
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/Network/Session/NetTableID.h"

#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>

namespace sw
{
    struct NetEndpointDesc;

    /**
     * @class NetMessageChannel
     * @brief 종류 바이트마다 B 타입 하나를 등록하고, 봉인으로 와이어 버전을 만든 뒤 본문만 주고받습니다.
     */
    class SW_API NetMessageChannel
    {
    public:
        NetMessageChannel();

        /**
         * @brief 종류 @p type(게임의 `NetMessageTypeTable` 에서 꺼낸 번호)에 타입 @p T 를 등록합니다. 레이아웃 스키마가 없거나(이유를 로그에), 이미 봉인했거나, 같은 종류가 이미 있으면 오류 로그와 false 입니다.
         */
        template <typename T>
        [[nodiscard]] bool registerMessage( NetMessageTypeID type )
        {
            const expected<const LayoutSchema*> schema = LayoutSerializer::findSchema<T>();
            if ( schema.has_value() == false )
            {
                logMissingSchema( ReflectTypeName::typeFullyQualifiedName<T>(), schema.error() );
                return false;
            }
            return addEntry( EntryRole::Message, type.getValue(), LayoutSerializer::getSchemaHash<T>() );
        }

        /**
         * @brief 씬 오브젝트 타입 @p type 에 타입 @p T 의 복제 스키마(`Replicated` 칸)를 등록합니다. 스키마가 없거나(이유를 로그에), 이미 봉인했거나, 같은 타입 번호가 이미 있으면 false 입니다.
         */
        template <typename T>
        [[nodiscard]] bool registerReplicatedType( NetObjectTypeID type )
        {
            const expected<const LayoutSchema*> schema = ReplicatedLayout::findSchema<T>();
            if ( schema.has_value() == false )
            {
                logMissingSchema( ReflectTypeName::typeFullyQualifiedName<T>(), schema.error() );
                return false;
            }
            return addEntry( EntryRole::Replicated, static_cast<uint8>( type.getValue() ), ReplicatedLayout::getSchemaHash<T>() ); // 표가 1 ~ 255 를 지킨다
        }

        /** @brief 표 @p types 의 줄마다 그 번호에 상태 형식을 등록합니다(상태가 void 인 줄은 건너뛴다). 하나라도 실패하면 거기서 멈추고 false 입니다. */
        template <typename... TDesc>
        [[nodiscard]] bool registerReplicatedTypes( NetObjectTypeTable<TDesc...> /*types*/ )
        {
            return ( registerReplicatedDesc<TDesc>( NetObjectTypeTable<TDesc...>::template get<typename TDesc::Key>() ) && ... );
        }

        /**
         * @brief 등록한 (역할, 번호, 스키마 해시) 를 역할 · 번호 순으로 접은 값입니다. 등록이 없으면 0 입니다(와이어 버전이 바뀌지 않는다).
         * @details 등록 순서와 무관하다. 전역 세션이 와이어 버전에 섞는다(`NetSessionSubsystem::combineWireContent`).
         */
        [[nodiscard]] uint64 computeSchemaHash() const;

        /**
         * @brief 등록을 닫고, @p baseSettings 의 와이어 버전에 등록한 (종류, 스키마 해시) 를 종류 순으로 섞은 설정을 @p outSettings 에 줍니다.
         * @details 두 번째 봉인과 등록이 하나도 없는 봉인은 오류 로그와 false 입니다(빈 채널은 섞을 것이 없어 버전이 기반과 같아진다 — 채널을 쓰지 않는 것과 구별되지 않는다).
         */
        [[nodiscard]] bool seal( const NetEndpointDesc& baseSettings, NetEndpointDesc& outSettings );
        bool               isSealed() const { return _bSealed == SW_TRUE; }

        /** @brief 종류 바이트와 본문(스키마 해시 머리 없이)을 @p outWriter 에 씁니다. 봉인 전이거나, 그 종류에 @p T 를 등록하지 않았거나, 범위 밖 값이면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool writeMessage( NetMessageTypeID type, const T& value, NetMessageWriter& outWriter ) const
        {
            // 스키마는 메시지마다 한 번만 찾는다 — 해시용 찾기와 본문용 찾기를 따로 하면 레지스트리 잠금 조회가 두 번이다.
            const LayoutSchema& schema = LayoutSerializer::requireSchema<T>();
            if ( isRegisteredForUse( EntryRole::Message, type.getValue(), LayoutSerializer::getSchemaHash( schema ) ) == false )
                return false;
            return LayoutSerializer::writeBodyWithSchema( schema, &value, outWriter.begin( type.getValue() ) );
        }

        /**
         * @brief 받은 메시지의 첫 바이트(종류)를 읽어 @p types 에 든 번호로 바꿉니다. 잘렸거나 모음에 없는 종류면 오류 로그와 nullopt 입니다.
         * @details 첫 바이트로 라우팅하는 길은 이것뿐이다. 받은 바이트를 표 번호의 `getValue()` 와 견주면 받지 않는 종류까지 그 처리기로 넘어간다.
         */
        [[nodiscard]] static optional<NetMessageTypeID> readType( const NetMessageTypeSet& types, BitReader& inoutReader );

        /**
         * @brief 받은 본문(@p body — 종류 바이트 다음부터)을 읽습니다. 봉인 전이거나 그 종류에 @p T 를 등록하지 않았으면 `SchemaMismatch` 입니다(이 채널의 스키마가 아니다).
         * @details `Ok` 일 때만 @p inoutValue 를 바꾼다(`LayoutSerializer::read` 와 같다).
         */
        template <typename T>
        [[nodiscard]] LayoutReadResult readMessage( NetMessageTypeID type, BitReader& body, T& inoutValue ) const
        {
            const LayoutSchema& schema = LayoutSerializer::requireSchema<T>();
            if ( isRegisteredForUse( EntryRole::Message, type.getValue(), LayoutSerializer::getSchemaHash( schema ) ) == false )
                return LayoutReadResult::SchemaMismatch;
            return LayoutSerializer::readBody( schema, body, inoutValue );
        }

        /** @brief 씬 오브젝트 타입 @p type 의 복제 상태(`Replicated` 칸)를 씁니다. 봉인 전이거나, 그 번호에 @p T 를 등록하지 않았거나, 범위 밖 값이면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool writeReplicated( NetObjectTypeID type, const T& value, BitWriter& outWriter ) const
        {
            const LayoutSchema& schema = ReplicatedLayout::requireSchema<T>();
            if ( isRegisteredForUse( EntryRole::Replicated, static_cast<uint8>( type.getValue() ), ReplicatedLayout::getSchemaHash( schema ) ) == false )
                return false;
            return ReplicatedLayout::writeFull( schema, value, outWriter );
        }

        /**
         * @brief 받은 복제 상태를 라이브 객체 @p inoutValue 에 읽습니다. 봉인 전이거나 그 번호에 @p T 를 등록하지 않았으면 `SchemaMismatch` 입니다. `Ok` 일 때만 @p inoutValue 를 바꿉니다.
         * @details 값이 바뀐 칸의 `RepNotify` 를 읽은 뒤에 부른다(`ReplicatedLayout::readFullNotify`, 범위 검사를 통과한 값에만). 상태 구조체에 읽을 때는 `ReplicatedLayout::readFull` 을 쓴다.
         */
        template <typename T>
        [[nodiscard]] LayoutReadResult readReplicated( NetObjectTypeID type, BitReader& body, T& inoutValue, DynamicBitset* pOutChanged ) const
        {
            const LayoutSchema& schema = ReplicatedLayout::requireSchema<T>();
            if ( isRegisteredForUse( EntryRole::Replicated, static_cast<uint8>( type.getValue() ), ReplicatedLayout::getSchemaHash( schema ) ) == false )
                return LayoutReadResult::SchemaMismatch;
            return ReplicatedLayout::readFullNotify( schema, body, inoutValue, pOutChanged );
        }

    private:
        /** @brief 등록 한 줄의 역할입니다. 번호는 역할마다 따로다(메시지 종류 · 씬 오브젝트 타입). */
        ENUM()
        enum class EntryRole : uint8
        {
            Message,
            Replicated,
        };

        struct Entry
        {
            uint64    _schemaHash{ 0 };
            uint8     _type{ 0 };
            EntryRole _role{ EntryRole::Message };

            /** @brief (역할, 번호) 순입니다. 등록 순서와 무관한 해시 · 와이어 버전이 이 순서로 접힌다. */
            static bool isBefore( const Entry& left, const Entry& right ) { return left._role != right._role ? left._role < right._role : left._type < right._type; }
        };

        template <typename TDesc>
        [[nodiscard]] bool registerReplicatedDesc( NetObjectTypeID type )
        {
            if constexpr ( std::is_void_v<typename TDesc::State> )
                return true;
            else
                return registerReplicatedType<typename TDesc::State>( type );
        }

        [[nodiscard]] bool addEntry( EntryRole role, uint8 type, uint64 schemaHash );
        /** @brief 봉인했고 @p role 의 @p type 에 @p schemaHash 를 등록했으면 true 입니다. 아니면 오류 로그를 남깁니다(호출부 결함이다). */
        bool        isRegisteredForUse( EntryRole role, uint8 type, uint64 schemaHash ) const;
        static void logMissingSchema( const hashed_string& typeFullyQualifiedName, const Error& reason );

    private:
        vector<Entry> _listEntry; ///< 종류 순(봉인이 정렬한다)
        uint8         _bSealed;
    };
} // namespace sw
