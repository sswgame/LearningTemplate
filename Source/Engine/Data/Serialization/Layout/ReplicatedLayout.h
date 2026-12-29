/**
 * @file ReplicatedLayout.h
 * @brief 복제 스키마입니다 — 타입의 `PROPERTY( Replicated )` 칸만 스키마 결합형 해석기로 쓰고 읽습니다. 생성기가 낸 두 번째 표(`LayoutSchema::_pReplicatedSchema`)를 씁니다.
 * @details 언리얼 `UPROPERTY( Replicated )` + `FRepLayout`, Iris `FReplicationStateDescriptor`, 유니티 Netcode `[GhostField]` 자리다.
 *          - 같은 칸을 컴포넌트와 손 스냅샷 두 곳이 알지 않게 한다: 칸 선언(`Replicated` · `Min` · `Max` · `Step` · `MaxCount`)이 곧 와이어다. 양자화 키는 따로 없다.
 *          - 스키마 해시는 스트림에 싣지 않는다. 핸드셰이크가 확인한다(`NetMessageChannel::registerReplicatedType` 이 와이어 버전에 섞는다) — 칸 순서 · 범위가
 *            다른 빌드는 연결 때 `VersionMismatch` 로 갈린다. 그래서 이 바이트는 그 채널로 확인한 연결 안에서만 오간다.
 *          - 여기는 통째 쓰기다(`writeFull`). 바뀐 칸만 싣는 일은 바깥(`NetSnapshot` 의 조각 델타)이 한다 — 조각마다 바뀐 판으로 골라 연결마다 기준 바이트를 두지 않고, 손 상태 바이트도 같은 길이다.
 *          - 스키마는 그 타입이 선언한 칸만이다. 기반 타입에 `Replicated` 칸이 있으면 찾기(`findSchema`)가 오류다 — 조용히 빼면 그 칸이 복제되지 않는다.
 *          - 읽기는 원자적이다(`LayoutSerializer::read` 와 같다). 상태 구조체 · 보간 표본에 읽는 `readFull` 은 알림이 없고, 라이브 객체에 받는 `readFullNotify` 가 바뀐 칸의
 *            RepNotify(`PropertyRoleUtil::callRepNotify`)를 읽기 뒤에 부른다(언리얼 `ReplicatedUsing` · `OnRep_`, 유니티 `NetworkVariable.OnValueChanged`).
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

namespace sw
{
    /**
     * @struct ReplicatedLayout
     * @brief 파일 머리말 참고.
     */
    struct SW_API ReplicatedLayout
    {

        template <typename T>
        [[nodiscard]] static expected<const LayoutSchema*> findSchema()
        {
            return LayoutSerializer::findSchemaWith<T>( &ReplicatedLayout::findSchema );
        }

        /** @brief 복제 스키마의 해시입니다(정규 문자열 `R=…` 과 의존 스키마 해시 — 칸 순서 · 범위 키 · 형식이 바뀌면 바뀐다). */
        [[nodiscard]] static uint64 getSchemaHash( const LayoutSchema& schema ) { return LayoutSerializer::getSchemaHash( schema ); }

        template <typename T>
        [[nodiscard]] static uint64 getSchemaHash()
        {
            return getSchemaHash( requireSchema<T>() );
        }

        /** @brief `Replicated` 칸을 선언 순서로 씁니다(스키마 해시 머리 없이). 범위 밖 값이면 false 이고 @p writer 에는 쓰다 만 비트가 남습니다. */
        template <typename T>
        [[nodiscard]] static bool writeFull( const T& object, BitWriter& writer )
        {
            return writeFull( requireSchema<T>(), object, writer );
        }
        /** @brief 스키마를 이미 찾은 호출자(`NetMessageChannel` 이 등록 확인에 같은 스키마를 쓴다)가 레지스트리를 다시 찾지 않게 한다. */
        template <typename T>
        [[nodiscard]] static bool writeFull( const LayoutSchema& schema, const T& object, BitWriter& writer )
        {
            return LayoutSerializer::writeBodyWithSchema( schema, &object, writer );
        }

        /** @brief 복제 스키마를 이름으로 찾습니다. 없으면 이유를 남기고 멈춥니다. 스키마를 여러 번 쓰는 호출자가 한 번만 찾도록 연다. */
        template <typename T>
        static const LayoutSchema& requireSchema()
        {
            return LayoutSerializer::requireSchemaWith<T>( &ReplicatedLayout::findSchema );
        }

        /**
         * @brief `writeFull` 이 쓴 칸을 읽습니다. 뒤에 다른 값이 이어질 수 있어 남은 비트는 보지 않습니다. `Ok` 일 때만 @p inoutObject 를 바꿉니다.
         * @param pOutChanged 있으면 칸 수만큼 늘리고 값이 바뀐 칸(선언 순서 번호)의 비트를 세웁니다.
         */
        template <typename T>
        [[nodiscard]] static LayoutReadResult readFull( BitReader& reader, T& inoutObject, DynamicBitset* pOutChanged )
        {
            return readFull( requireSchema<T>(), reader, inoutObject, pOutChanged );
        }
        template <typename T>
        [[nodiscard]] static LayoutReadResult readFull( const LayoutSchema& schema, BitReader& reader, T& inoutObject, DynamicBitset* pOutChanged )
        {
            T                      temporary = inoutObject; // 스키마에 없는 칸은 이 복사본에서 이어진다
            const LayoutReadResult result    = LayoutSerializer::readPropertiesWithSchema( schema, reader, &temporary );
            if ( result != LayoutReadResult::Ok )
                return result;
            if ( pOutChanged != nullptr )
                collectChangedProperties( schema, &inoutObject, &temporary, *pOutChanged );
            inoutObject = std::move( temporary );
            return LayoutReadResult::Ok;
        }

        /**
         * @brief 라이브 객체 @p inoutObject 에 `readFull` 로 받고, 값이 바뀐 칸의 `RepNotify` 를 받은 값을 다 쓴 뒤 칸 선언 순서로 부릅니다.
         * @details 이전 값은 읽기 전 사본에서 준다. `Ok` 가 아니면 객체는 그대로이고 부르지 않는다. `RepNotify` 가 있는 칸이 없는 타입은 `readFull` 과 같은 비용이다(사본 · 바뀜 비트가 없다).
         *          `readFull` 은 알림이 없다 — 상태 구조체 · 보간 표본에 읽는 길이 알림을 부르면 라이브 객체가 아닌 값에 부른다.
         * @param pOutChanged 있으면 `readFull` 과 같이 바뀐 칸 비트를 줍니다.
         */
        template <typename T>
        [[nodiscard]] static LayoutReadResult readFullNotify( BitReader& reader, T& inoutObject, DynamicBitset* pOutChanged )
        {
            return readFullNotify( requireSchema<T>(), reader, inoutObject, pOutChanged );
        }
        template <typename T>
        [[nodiscard]] static LayoutReadResult readFullNotify( const LayoutSchema& schema, BitReader& reader, T& inoutObject, DynamicBitset* pOutChanged )
        {
            const TypeInfo* pType = T::StaticType();
            if ( pType == nullptr || hasRepNotify( *pType ) == false )
                return readFull( schema, reader, inoutObject, pOutChanged );
            const T                before = inoutObject;
            DynamicBitset          localChanged;
            DynamicBitset&         changed = pOutChanged != nullptr ? *pOutChanged : localChanged;
            const LayoutReadResult result  = readFull( schema, reader, inoutObject, &changed );
            if ( result == LayoutReadResult::Ok )
                notifyChanged( *pType, changed, &before, &inoutObject );
            return result;
        }

        /** @brief @p object 하나만 `writeFull` 로 @p inoutBytes 에 씁니다(앞 내용은 비우고 블록은 다시 쓴다 — 복제 객체 상태 · 몸 상태 바이트). 범위 밖 값이면 false 입니다. */
        template <typename T>
        [[nodiscard]] static bool writeFullBytes( const T& object, vector<uint8>& inoutBytes )
        {
            BitWriter writer{ std::move( inoutBytes ) };
            writer.clear();
            const bool bWritten = writeFull( object, writer );
            inoutBytes          = writer.releaseBytes();
            return bWritten;
        }

        /** @brief `writeFullBytes` 가 쓴 바이트를 읽습니다. 깨졌거나 범위 밖이면 false 이고 @p inoutObject 는 그대로입니다. */
        template <typename T>
        [[nodiscard]] static bool readFullBytes( const vector<uint8>& bytes, T& inoutObject )
        {
            BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
            return readFull( reader, inoutObject, nullptr ) == LayoutReadResult::Ok;
        }

    private:
        static void collectChangedProperties( const LayoutSchema& schema, const void* pBefore, const void* pAfter, DynamicBitset& outChanged );
        /** @brief 이 타입이 선언한 `Replicated` 칸 가운데 `RepNotify` 가 있는 칸이 있으면 true 입니다. */
        static bool hasRepNotify( const TypeInfo& type );
        /** @brief @p changed 의 비트(복제 칸 선언 순서)가 선 칸의 `RepNotify` 를 @p pAfter 객체에 부릅니다. @p pBefore 는 읽기 전 사본의 객체 주소입니다. */
        static void notifyChanged( const TypeInfo& type, const DynamicBitset& changed, const void* pBefore, void* pAfter );
        /**
         * @brief @p type 의 복제 스키마(그 타입이 선언한 `Replicated` 칸만 든 스키마)입니다.
         * @return `Replicated` 칸이 없거나(NotFound), 기반 타입에 `Replicated` 칸이 있거나, 칸이 의존하는 스키마가 적격이 아니면 그 이유입니다.
         */
        [[nodiscard]] static expected<const LayoutSchema*> findSchema( const TypeInfo& type );
    };
} // namespace sw
