/**
 * @file ILocalStore.h
 * @brief 클라이언트 로컬 저장 계약을 정의합니다.
 * @details 슬롯(이름에서 바이트로) 하나씩 원자적으로 읽고, 쓰고, 지우고, 나열한다.
 *          작업을 요청하고(`submit*`) 완료를 회수하는(`pollCompletions`) 방식이라 게임 스레드는 디스크를 기다리지 않는다.
 *          언리얼의 `ISaveGameSystem`(슬롯 이름과 바이트, 플랫폼별 저장)에 해당하고, 그 위의 `SaveGame` 이 `USaveGame` 에 해당한다.
 *
 *          - 슬롯 이름은 ASCII `[0-9a-z_.-]`(64 자 이하)이고, `/` 로 한 단계 그룹 하나까지 둘 수 있다(`save/slot0`). 대소문자를 가리지 않는 파일 시스템에서도 같다.
 *          - 쓰기는 슬롯 하나 단위로 원자적이다. 도중에 꺼져도 옛 내용이나 새 내용 중 하나가 남는다. 파일은 임시 파일을 쓰고 이름을 바꾸며, SQLite 는 한 문으로 쓴다.
 *          - 모든 저장소가 같은 봉투(`LocalSealContext`: 형식 버전, 코덱, 봉인, CRC/태그)를 쓴다. 저장소를 바꿔도 같은 바이트이다.
 *          - 서버 계약(`ServiceStore`: 64 KiB 레코드, 여러 키 트랜잭션)은 쓰지 않는다. 파일 저장소가 지킬 수 없는 약속이기 때문이다. 경쟁 데이터의 원본은 서버이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Compression/CompressionCodecKind.h"

namespace sw
{
    enum class LocalStoreResult : uint8
    {
        Ok = 0,
        NotFound,
        Corrupt,  ///< 봉투, 체크섬, 태그가 맞지 않는다(변조나 반쪽 쓰기. 원자 쓰기라 보통은 변조)
        WrongKey, ///< 봉인을 풀 키가 이 장치 · 계정 것이 아니다
        IOError,  ///< 디스크 가득 참, 권한, 경로, 종료된 저장소
        Invalid,  ///< 슬롯 이름 규칙이나 크기 상한(64 MiB) 위반, 또는 봉인할 암호 인터페이스가 없다
        Tampered  ///< 봉투의 봉인이 슬롯이 바라는 봉인과 다르거나 AEAD 태그가 틀렸다. 직전 세대로 돌아가지 않는다(되감기 막기)
    };
} // namespace sw

namespace sw
{
    enum class LocalStoreOperation : uint8
    {
        Read = 0,
        Write,
        Erase,
        List ///< 그룹 접두로 슬롯 이름, 크기, 쓴 시각을 나열한다
    };
} // namespace sw

namespace sw
{
    /** @brief 봉투의 봉인 방식입니다. */
    enum class LocalStoreSeal : uint8
    {
        None = 0,      ///< CRC32 만(사람이 열어 볼 세이브 · 개발)
        Authenticated, ///< AEAD 태그. 고치면 Corrupt 다(가벼운 변조 막기, 내용은 보인다)
        Encrypted      ///< AEAD. 내용도 숨긴다(계정 연동 토큰, 결제 대기 영수증)
    };
} // namespace sw

namespace sw
{
    /** @brief 슬롯 하나를 쓸 때의 선택 사항입니다. */
    struct LocalStoreWriteParams
    {
        uint32               _formatVersion{ 0 };                             ///< 쓰는 쪽의 형식 버전. 읽을 때 그대로 돌려준다. 옛 버전 리더를 두지 않으므로 다르면 부르는 쪽이 거절한다
        CompressionCodecKind _compressionCodec{ CompressionCodecKind::None }; ///< 줄지 않으면 원문으로 둔다
        LocalStoreSeal       _seal{ LocalStoreSeal::None };
    };
} // namespace sw

namespace sw
{
    struct LocalSlotEntry
    {
        string               _slot{};
        int64                _byteCount{ 0 }; ///< 봉투 크기
        FileTimeMilliseconds _writtenAt{};    ///< 이 기계의 파일 시계. 같은 기계 안에서만 비교한다
    };
} // namespace sw

namespace sw
{
    /** @brief 끝난 요청 하나입니다. */
    struct LocalStoreCompletion
    {
        vector<uint8>          _bytes{};         ///< Read 에서 봉투를 연 본문
        vector<LocalSlotEntry> _listSlotEntry{}; ///< List 결과. 이름순
        string                 _slot{};          ///< Read, Write, Erase 의 슬롯이거나 List 의 그룹 접두
        uint64                 _requestID{ 0 };
        uint32                 _formatVersion{ 0 }; ///< Read 에서 쓸 때의 버전
        LocalStoreResult       _result{ LocalStoreResult::Ok };
        LocalStoreOperation    _operation{ LocalStoreOperation::Read };
    };
} // namespace sw

namespace sw
{
    /**
     * @class ILocalStoreKeyProvider
     * @brief 봉인 키(32 B)를 줍니다. 기본은 장치 키(`LocalDeviceKeyProvider`)이며, 계정 단위 키(서버가 준 것)로 바꿀 수 있습니다.
     * @details 저장소 스레드에서 불릴 수 있다.
     */
    class ILocalStoreKeyProvider
    {
    public:
        static constexpr int32 kKeySize = 32;

        ILocalStoreKeyProvider()          = default;
        virtual ~ILocalStoreKeyProvider() = default;

        ILocalStoreKeyProvider( const ILocalStoreKeyProvider& )            = delete;
        ILocalStoreKeyProvider& operator=( const ILocalStoreKeyProvider& ) = delete;

        [[nodiscard]] virtual bool tryGetSealKey( uint8 ( &outKey )[kKeySize] ) = 0;
    };
} // namespace sw

namespace sw
{
    struct LocalStoreRequest;

    /**
     * @class ILocalStore
     * @brief 로컬 저장의 프런트입니다. 게임 스레드 하나가 작업을 요청하고 회수하며, 완료는 요청한 순서대로 옵니다.
     * @details 구현은 두 가지가 있다.
     *          `MemoryLocalStore` 는 테스트용이며 즉시 실행한다.
     *          `ThreadedLocalStore` 는 전용 스레드 하나와 슬롯 저장소(파일, SQLite)를 쓴다.
     */
    class SW_GAME_API ILocalStore
    {
    public:
        static constexpr int64 kMaxSlotSize     = static_cast<int64>( 64 * constant::memory::kBytesPerMegabyte );
        static constexpr int32 kMaxSlotNameSize = 64;

        ILocalStore()          = default;
        virtual ~ILocalStore() = default;

        ILocalStore( const ILocalStore& )            = delete;
        ILocalStore& operator=( const ILocalStore& ) = delete;

        /** @brief 슬롯 하나를 읽습니다. @p seal 은 그 슬롯을 쓰는 쪽이 정한 봉인이며, 봉투 머리의 봉인이 다르면 Tampered 다(머리는 열쇠 없이 고칠 수 있다). */
        uint64 submitRead( string_view slot, LocalStoreSeal seal );
        uint64 submitWrite( string_view slot, vector<uint8> bytes, const LocalStoreWriteParams& params );
        uint64 submitErase( string_view slot );
        /** @brief 그룹 접두(`save/`)로 나열합니다. 빈 문자열이면 모두 나열합니다. */
        uint64        submitList( string_view groupPrefix );
        virtual int32 pollCompletions( vector<LocalStoreCompletion>& outListCompletion ) = 0;
        /** @brief 맡겼지만 `pollCompletions` 로 아직 거두지 않은 요청 수입니다(끝났어도 거두기 전에는 센다). 0 인데 답을 못 받은 요청은 잃은 것이다(`LocalPlatformServices::readSlot`). */
        virtual int32 getPendingCount() const = 0;
        /**
         * @brief 거둘 완료가 생기거나 남은 일이 없거나 @p timeout 이 지날 때까지 기다립니다(거두지는 않는다 — 그 뒤에 `pollCompletions` 를 부른다).
         * @details 완료를 간격마다 묻지 않게 하는 자리다(종료의 `LocalStoreChannel::flush`, 기동의 `LocalPlatformServices::readSlot`). 요청을 그 자리에서 실행하는 구현은 기다릴 것이 없다.
         */
        virtual void waitForCompletion( Duration timeout ) = 0;
        /** @brief 남은 쓰기와 지우기를 끝까지 마치고 종료합니다. 종료할 때 세이브를 잃지 않게 하려는 것이며, 남은 읽기와 나열은 IOError 입니다. 그 뒤에 맡긴 일도 IOError 입니다. */
        virtual void shutdown() = 0;

        /** @brief 슬롯 이름이 규칙을 지키면 true 입니다. 규칙은 `[0-9a-z_.-]` 1..64 자이고, `/` 는 하나까지이며, 빈 마디와 `.` 으로 시작하는 마디는 없어야 합니다. */
        static bool isValidSlotName( string_view slot );
        /** @brief 나열 접두가 규칙을 지키면 true 입니다. 규칙은 빈 문자열이거나 `<그룹>/` 입니다. */
        static bool isValidGroupPrefix( string_view groupPrefix );

    protected:
        /** @brief `submit*` 이 지은 요청 하나를 맡기고 번호를 매겨 돌려줍니다. 구현은 언제 · 어느 스레드에서 실행할지만 정한다(즉시 · 전용 스레드). */
        virtual uint64 submit( LocalStoreRequest&& request ) = 0;
    };
} // namespace sw
