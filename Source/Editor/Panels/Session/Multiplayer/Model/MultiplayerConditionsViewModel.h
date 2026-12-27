/**
 * @file MultiplayerConditionsViewModel.h
 * @brief Multiplayer 창 Conditions 탭의 ViewModel — 대상 프로세스의 회선 패널 값과 프리셋 단추를 모으고(`gather`), 회선 · 프리셋 · 끊기 · 재접속 · 스파이크 · 통계 명령을 받습니다. ImGui 를 모릅니다.
 * @details 명령은 그 프로세스의 표준 입력에 개발 명령(`net.emulation` …)으로 간다(서버 디버깅 S4, 언리얼 Net Emulation · 유니티 Network Simulator).
 *          패널 값은 프로세스마다 따로 들고, 세션이 새로 서면(포트가 바뀌면) 지운다 — 자식은 `-gv_netEmulation*` 기본값(꺼짐)으로 다시 뜬다.
 *          자식 프로세스의 회선이지 씬 문서가 아니라 되돌리기에 남지 않는다. 감시 값(`Editor.NetPlayResentMessages` …)과 개발 명령(`netplay.command` · `stats` · `waitResent`)도 이 .cpp 에 있다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/System/Config/Network/NetEmulationPresetTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NetEmulationConditions;
} // namespace sw

namespace sw::editor
{
    /** @brief 회선 조건을 적용할 방향입니다. 대상 프로세스에서 본 방향이다 — 클라이언트의 Up 은 클라이언트 → 서버입니다. */
    enum class NetEmulationDirection : uint8
    {
        Up = 0, ///< 보내는 쪽(`NetEmulationTransport::setDefaultConditions`)
        Down,   ///< 받는 쪽(`NetEmulationTransport::setIncomingConditions`)
        Both,
    };

    /**
     * @brief 한 방향 회선의 패널 값(슬라이더 단위)과 자식 프로세스에 보내는 명령 글입니다.
     * @details 조건 자체(프리셋 값, 덮어쓰기 글의 키)는 Core `NetEmulationConditions` 가 원본이고, 여기는 패널 단위(ms · % · KB/s)로 옮기는 일만 한다.
     */
    struct EditorNetEmulationParams
    {
        float32 _latencyMilliseconds{ 0.0f };
        float32 _jitterMilliseconds{ 0.0f };
        float32 _lossPercent{ 0.0f };
        int32   _bandwidthKilobytesPerSecond{ 0 }; ///< 0 이면 제한 없음

        /** @brief 슬라이더 상한입니다(한 방향). */
        static constexpr float32 kMaxLatencyMilliseconds         = 1000.0f;
        static constexpr float32 kMaxJitterMilliseconds          = 500.0f;
        static constexpr int32   kMaxBandwidthKilobytesPerSecond = 10240;
        /** @brief 스파이크(모두 버리기)의 기본 길이(초)입니다. */
        static constexpr Duration kDefaultSpikeSeconds = Duration::fromSeconds( 3 );

        /** @brief 조건에서 패널 값을 만듭니다(지연 · 흔들림 · 손실 · 대역폭 — 중복 · 순서 바꿈은 패널에 없다). */
        static EditorNetEmulationParams makeLinkParams( const NetEmulationConditions& conditions );
        /** @brief 패널 값을 조건으로 바꿉니다. 패널에 없는 칸은 기본값입니다. */
        static NetEmulationConditions makeConditions( const EditorNetEmulationParams& emulationParams );

        /** @brief `net.emulation <up|down|both> latency=… …` — 그 방향을 이 값으로 둡니다(앞 상태와 상관없이). */
        static string makeLinkCommand( NetEmulationDirection direction, const EditorNetEmulationParams& emulationParams );
        /** @brief `net.emulation both <프리셋>` — 두 방향을 프리셋으로 둡니다(양쪽이 같은 값이면 왕복이 그 회선이다). */
        static string makePresetCommand( string_view presetName );
        /** @brief `net.emulation spike <초>` — 그동안 보내고 받는 것을 모두 버립니다. */
        static string      makeSpikeCommand( Duration spike );
        static const utf8* toString( NetEmulationDirection direction );

        /**
         * @brief 명령 대상 글(`server` · `client<N>` · `clients` · `all` · 프로세스 번호)을 프로세스 번호 구간으로 읽습니다.
         * @details 0 번이 서버이고 클라이언트 N 은 N 번이다. 구간이 비거나 없는 번호면 false 입니다.
         */
        [[nodiscard]] static bool tryParseTarget( string_view text, int32 processCount, int32& outFirstIndex, int32& outLastIndex );
    };

    /** @brief Conditions 탭이 한 프레임 그릴 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
    struct MultiplayerConditionsViewState
    {
        vector<string>           _listPresetLabel{};              ///< 프리셋 단추 이름(엔진 프리셋 표의 순서 — `applyPreset` 의 번호)
        EditorNetEmulationParams _up{};                           ///< 대상의 보내는 쪽 패널 값
        EditorNetEmulationParams _down{};                         ///< 대상의 받는 쪽 패널 값
        uint8                    _bActive{ SW_FALSE };            ///< 세션이 돌고 대상이 있다 — 아니면 안내 한 줄만 그린다
        uint8                    _bPresetTableFailed{ SW_FALSE }; ///< 프리셋 표를 읽지 못했다 — 단추 자리에 그렇다고 적는다
    };

    /**
     * @class MultiplayerConditionsViewModel
     * @brief Conditions 탭의 ViewModel 입니다. 파일 머리말 참고. 명령의 @p bApplyToAll 이 참이면 대상 대신 모든 프로세스에 보냅니다.
     */
    REFLECT( DevOnly )
    class MultiplayerConditionsViewModel
    {
    public:
        REFLECT_BODY( DevOnly );

        /** @brief 프로세스 하나의 패널 값입니다. 값 구조체뿐이라 공개하고, 테스트가 `findLink` 의 반환 형식을 이름으로 쓴다. */
        struct ProcessLink
        {
            EditorNetEmulationParams _up{};
            EditorNetEmulationParams _down{};
        };

        MultiplayerConditionsViewModel();

        /** @brief 대상 @p targetIndex 의 패널 값을 채웁니다. 세션이 돌지 않거나 대상이 없으면 패널 값을 지우고 `_bActive` 가 거짓입니다. 프리셋 표는 처음 쓸 때 한 번 읽습니다. */
        void gather( optional<int32> targetIndex, MultiplayerConditionsViewState& outState );
        /** @brief 대상의 패널 값을 둡니다(슬라이더를 끄는 동안 — 보내지 않는다). */
        void setLink( int32 targetIndex, const EditorNetEmulationParams& up, const EditorNetEmulationParams& down );
        /** @brief 대상의 한 방향 패널 값을 그 프로세스(들)에 보냅니다(슬라이더를 놓았을 때). */
        void sendLink( NetEmulationDirection direction, int32 targetIndex, bool bApplyToAll );
        /** @brief 프리셋 @p presetIndex 를 두 방향 패널 값으로 두고 보냅니다(왕복이 그 회선이 된다). */
        void applyPreset( size_t presetIndex, int32 targetIndex, bool bApplyToAll );
        void disconnect( int32 targetIndex, bool bApplyToAll );
        void reconnect( int32 targetIndex, bool bApplyToAll );
        /** @brief @p duration 동안 보내고 받는 것을 모두 버립니다. */
        void spike( Duration duration, int32 targetIndex, bool bApplyToAll );
        /** @brief `net.emulation stats` 를 물어 보고를 새로 받습니다(답은 세션의 프로세스 값에 온다). */
        void refreshStats( int32 targetIndex, bool bApplyToAll );

    private:
        /** @brief 대상(또는 모두)에 명령 한 줄을 보냅니다. 끝난 프로세스는 경고로 알립니다. */
        void sendToTargets( int32 targetIndex, bool bApplyToAll, const string& command );
        /** @brief 모든 프로세스의 @p direction 쪽 패널 값을 @p params 로 둡니다(모두에 보낼 때). 테스트는 개발 메서드로 세션 없이 부른다. */
        FUNCTION( DevOnly )
        void setAllLinks( NetEmulationDirection direction, const EditorNetEmulationParams& params );
        /** @brief 대상의 패널 값입니다. 번호가 없으면 nullptr 입니다(gather 가 세션 프로세스 수로 맞춘다). 테스트는 개발 메서드로 부른다. */
        FUNCTION( DevOnly )
        ProcessLink* findLink( int32 targetIndex );

    private:
        PROPERTY( Transient )
        vector<ProcessLink>     _listLink;
        NetEmulationPresetTable _presetTable;
        uint16                  _sessionPort;               ///< `_listLink` 가 맞춰진 세션(포트) — 바뀌면 지운다
        uint8                   _bPresetTableAttempted : 1; ///< 표를 읽어 봤다(실패도 한 번만 알린다)
        uint8                   _bPresetTableFailed    : 1;
    };
} // namespace sw::editor
