/**
 * @file ReplayFile.h
 * @brief 리플레이 파일(`.swreplay`, 표 `SWRP`) 하나입니다 — 머리(표 · 판 · 빌드 id), 트랙 덩이 목록, 끝 표시를 메모리에 들고 바이트로 쓰고 읽습니다.
 * @details 기록기는 틱마다 트랙 덩이를 `addChunk` 로 더하고 저장할 때 `write` 하고, 재생기 · 킬캠은 `read` 한 뒤 덩이를 틱 순서로 꺼낸다.
 *          언리얼은 `UDemoNetDriver` 가 패킷 · 체크포인트를 만들고 `INetworkReplayStreamer`(`FLocalFileNetworkReplayStreamer`)가 머리 · 덩이(Header · ReplayData ·
 *          Checkpoint · Event)를 파일에 둔다. 여기도 내용(트랙)과 그릇(이 형식)을 가르되, 그릇이 넷 패킷 대신 결정적 재생의 트랙(의도 · 프레임 시간 · 씨앗 · 도착 ·
 *          키 스냅샷 · 상태 해시)을 덩이로 든다. 덩이마다 CRC 를 붙여 기록기가 앞 바이트를 다시 읽지 않고 이어 쓸 수 있다.
 *
 *          바이트(리틀 엔디언): 머리 `[표 SWRP][판][빌드 id u64][CRC]` → 덩이 `[트랙 u32][틱 u32][바이트 수 u32][바이트][CRC]` 반복 → 끝 `[표 SWRE][덩이 수 u32][CRC]`.
 *          CRC 는 그 레코드의 앞 칸 전부(덩이는 머리 칸과 바이트)의 IEEE CRC32 다. 끝 뒤에 남은 바이트는 깨진 파일이다.
 *
 *          거절(읽기는 실패하면 이전 내용 그대로이고 로그 하나를 남긴다):
 *          - 다른 표 · 다른 판: `Format.HeadRefused`(`FormatDesc`). 옛 판을 읽지 않는다 — 리플레이는 같은 빌드에서만 같은 궤적이라 올리기 단계가 뜻이 없다.
 *          - 기록한 빌드 id 가 읽는 쪽의 것과 다름: `Replay.BuildMismatch`(언리얼 `ReplayCompatibleChangeList` 대조 자리).
 *          - 잘림 · CRC 틀림 · 끝 표시 없음 · 끝 뒤 바이트 · 모르는 트랙 · 덩이 수 틀림: `Replay.Truncated`.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"

#include "Engine/Serialization/Format/FormatDesc.h"

namespace sw
{
    /** @brief 덩이 하나가 든 트랙의 종류입니다. 파일에 번호로 적히므로 순서를 바꾸면 판을 올린다. */
    enum class ReplayTrack : uint8
    {
        Intent,      ///< 폰마다의 틱 의도(기록의 정본)
        FrameDelta,  ///< 기록한 프레임의 dt
        Seed,        ///< 난수 씨앗
        Arrival,     ///< 비동기 도착(스트리밍 · 로드 완료)을 틱에 묶은 표시
        Restore,     ///< 키 복원 표시(킬캠 복귀 · 되감기 자리)
        KeySnapshot, ///< 탐색용 키 상태 스냅샷
        StateHash,   ///< 틱의 상태 해시(재생이 갈라지면 멈춘다)
        RawInput,    ///< 원시 입력(QA 선택 트랙)
        Count,
    };

    /** @brief 트랙 덩이 하나입니다. 틱은 그 덩이가 다루는 첫 틱입니다. */
    struct ReplayChunk
    {
        vector<uint8> _bytes{};
        uint32        _tick{ 0 };
        ReplayTrack   _track{ ReplayTrack::Intent };

        bool operator==( const ReplayChunk& other ) const { return _track == other._track && _tick == other._tick && _bytes == other._bytes; }
    };

    /** @brief 빌드 id 에 접을 모듈 이미지 하나입니다(`ReplayFile::foldBuildID`). */
    struct ReplayModuleImage
    {
        string      _moduleName{};
        const void* _pAddressInside{ nullptr }; ///< 그 이미지 안의 주소(`ModuleBuildID::find`)
    };

    /**
     * @class ReplayFile
     * @brief 머리의 빌드 id 와 더한 순서의 덩이 목록입니다. 게임 스레드 하나에서 씁니다.
     */
    class SW_API ReplayFile
    {
    public:
        static constexpr FormatDesc kFormat{ "SWRP" };
        /** @brief 머리 바이트 수입니다(표 · 판 · 빌드 id · CRC). */
        static constexpr size_t kHeadBytes = FormatDesc::kHeadBytes + sizeof( uint64 ) + sizeof( uint32 );

        ReplayFile();
        /** @brief @p buildID 의 빌드가 기록하는 빈 파일입니다. 읽는 쪽은 같은 값을 넘겨야 받는다. */
        explicit ReplayFile( uint64 buildID );

        /** @brief 트랙 @p track 의 덩이를 더합니다. @p track 은 `Count` 보다 작아야 합니다. */
        void addChunk( ReplayTrack track, uint32 tick, vector<uint8> bytes );
        /** @brief 머리 · 덩이 · 끝 표시를 @p outBytes 에 씁니다(덮어씀). */
        void write( vector<uint8>& outBytes ) const;
        /**
         * @brief @p pData 의 @p byteCount 바이트를 읽어 이 파일을 바꿉니다. 빌드 id 가 @p expectedBuildID 와 같아야 받습니다.
         * @return 거절이면(파일 머리의 거절 규칙) @p sourceName 과 까닭을 남기고 false 이며 이 파일은 그대로입니다.
         */
        [[nodiscard]] bool read( const uint8* pData, size_t byteCount, uint64 expectedBuildID, string_view sourceName );
        /**
         * @brief `read` 와 같되 빌드 id 를 대조하지 않습니다. 기록한 빌드 id 는 `getBuildID` 가 답합니다.
         * @details 원시 입력(QA 선택 트랙)과 의도 트랙만 다른 폰에 틀어 주는 쪽(기록 조종자 에셋 · `intent.play`)이 쓴다. 둘 다 시뮬레이션 코드가 바뀐 빌드에서도
         *          뜻이 같은 입력이고 궤적을 검증하지 않는다. 같은 궤적을 검증하는 재생(상태 해시 · 키 스냅샷)은 같은 빌드에서만 맞아서 `read` 로 읽는다.
         */
        [[nodiscard]] bool readFromAnyBuild( const uint8* pData, size_t byteCount, string_view sourceName );

        /**
         * @brief 이 실행의 빌드 id 입니다. 실행 파일 · 엔진 이미지와 올린 모든 모듈 이미지(GameFramework · 키트 · 게임 · 편집기 DLL)의 `ModuleBuildID`(PE CodeView GUID · ELF build-id)를
         *        `foldBuildID` 로 접은 값입니다. 모듈은 엔진에 타입 · 등록 줄을 올린 이름(`ModuleRegistrationHostSubsystem`)으로 셉니다.
         * @details 링크마다 바뀌어 같은 바이너리인지 가른다(언리얼 `ReplayCompatibleChangeList` 는 체인지리스트 번호라 같은 번호의 로컬 빌드끼리는 못 가른다).
         *          배포는 모듈을 정적으로 링크해 실행 파일 하나다. 엔진이 서지 않은 실행(단위 테스트)은 실행 파일 · 엔진 이미지만 접는다.
         * @return 이미지 하나라도 빌드 id 가 없으면(웹 wasm 에는 ELF 노트가 없다) 비어 있고, 부르는 쪽은 기록을 거절한다. 폴백 값을 두면 다른 빌드를 같다고 보게 된다.
         */
        [[nodiscard]] static optional<uint64> findThisBuildID();
        /**
         * @brief 실행 파일 · 엔진 이미지의 빌드 id 다음에 @p listModuleImage 의 빌드 id 를 모듈 이름 순으로 FNV-1a 64 에 접습니다(받은 차례와 무관하다).
         * @return 이미지 하나라도 빌드 id 가 없으면 비어 있습니다.
         */
        [[nodiscard]] static optional<uint64> foldBuildID( vector<ReplayModuleImage> listModuleImage );

        uint64                     getBuildID() const { return _buildID; }
        const vector<ReplayChunk>& getChunks() const { return _listChunk; }

    private:
        /** @brief 두 읽기의 몸통입니다. @p pExpectedBuildID 가 nullptr 이면 빌드 id 를 대조하지 않습니다. */
        [[nodiscard]] bool readChecked( const uint8* pData, size_t byteCount, const uint64* pExpectedBuildID, string_view sourceName );

    private:
        vector<ReplayChunk> _listChunk;
        uint64              _buildID;
    };
} // namespace sw
