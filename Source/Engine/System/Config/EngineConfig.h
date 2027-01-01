#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/System/Config/DynamicResolutionSettings.h"
#include "Engine/System/Config/InputSettings.h"
#include "Engine/System/Config/MaterialQualityLevel.h"
#include "Engine/System/Config/Network/NetSendThrottleSettings.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/System/Config/RHIBackend.h"

#include "sw/config/CookContract.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{

    /**
     * @struct WindowSettings
     * @brief 주 창과 기본 렌더링 백엔드 설정입니다. 창 제목은 팩 설정(`PackEngineSettings::_windowTitle`)이 정합니다.
     * @details 값은 `Config/Engine/EngineConfig.json` 에 있습니다(이 헤더는 형식만). 예외는 `_defaultRHI` 하나로, 출처가 쿠킹 표 `default_rhi_backend` 입니다.
     */
    REFLECT()
    struct SW_API WindowSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        uint32 _width{}; ///< 클라이언트 영역 너비(픽셀)

        PROPERTY( Min = 1 )
        uint32 _height{}; ///< 클라이언트 영역 높이(픽셀)

        PROPERTY()
        RHIBackend _defaultRHI{ RHIBackend::SW_RHI_BACKEND_DEFAULT }; ///< 명령줄이 고르지 않았을 때 쓸 백엔드(값의 출처는 쿠킹 표 `default_rhi_backend` — 파일에 적으면 그것이 이긴다)

        PROPERTY()
        bool _bVSync{}; ///< 수직 동기화 여부
    };

    /**
     * @struct TextureFormatFamilySettings
     * @brief 압축 형식 묶음 하나입니다(BC · ASTC · ETC2). 용도마다 쓸 RHIFormat 이름을 적습니다 — 이 층은 RHI 를 모르므로 글이고 `TextureFormatFamily` 이 풀며, 모르는 이름은 오류입니다.
     * @details 쿠킹 변형의 파일 접미사(`a.dds` → `a.astc.dds`)는 묶음 이름으로 코드가 정합니다(`TextureFormatFamily` 의 곁 파일 규칙이 설정보다 먼저 등록된다). BC 의 색 형식은 임포트 규칙이 정해
     *          여기 값은 장치 지원을 묻는 대표입니다.
     */
    REFLECT()
    struct SW_API TextureFormatFamilySettings
    {
        REFLECT_BODY();

        PROPERTY()
        string _color{}; ///< 색 · 일반 데이터(임포트 규칙의 BC7 · BC3 · BC1)
        PROPERTY()
        string _normal{}; ///< 2채널 노멀맵(BC5)
        PROPERTY()
        string _mask{}; ///< 단일 채널(BC4)
        PROPERTY()
        string _hdr{}; ///< HDR(BC6H)
    };

    /** @struct TextureFormatTargetSettings @brief 배포 대상 하나의 형식 묶음 우선순위입니다. 실행 때 장치가 지원하는 첫 묶음을 고릅니다(웹은 두 벌 — 데스크톱 브라우저 BC, 모바일 브라우저 ASTC). */
    REFLECT()
    struct SW_API TextureFormatTargetSettings
    {
        REFLECT_BODY();

        PROPERTY()
        vector<string> _listPlatform{}; ///< 이 대상을 쓰는 빌드 플랫폼(`build::kPlatformName` — Windows · Linux · Android · Web). 플랫폼 하나는 대상 하나에만 든다
        PROPERTY()
        vector<string> _listFamily{}; ///< `TextureFormatSettings::_mapFamily` 의 키. 순서가 우선순위라 배열이다
    };

    /**
     * @struct TextureFormatSettings
     * @brief 텍스처 형식 쿠킹 표입니다. Godot 의 플랫폼별 압축 형식 파일 · 언리얼 `TextureFormatPriority` 자리입니다(기억에 의존한 비교).
     * @details 대상 · 묶음은 이름 → 객체 표다. 플랫폼 덮어쓰기(`Config/Platform/<플랫폼>/EngineConfig.json`)는 객체만 키 단위로 합치고 배열은 통째로 바꾸므로,
     *          배열이면 칸 하나를 바꾸려 해도 플랫폼 판이 목록 전체를 베껴야 한다. 옛 배열 꼴(`_listTarget` · `_listFamily`)은 모르는 키로 거절된다.
     */
    REFLECT()
    struct SW_API TextureFormatSettings
    {
        REFLECT_BODY();

        PROPERTY()
        map<string, TextureFormatTargetSettings> _mapTarget{}; ///< 키는 대상 이름. 실행은 빌드 플랫폼의 대상을 고르고(`findPlatformTarget`), 쿠킹은 모든 대상의 묶음을 굽는다(`tryResolveCookFamilies`)
        PROPERTY()
        map<string, TextureFormatFamilySettings> _mapFamily{}; ///< 키는 묶음 이름(대상의 `_listFamily` 가 가리킨다)
    };

    /**
     * @struct AudioSettings
     * @brief 오디오 서비스(`AudioSubsystem::initialize`)가 읽는 설정입니다 — 출력 장치 다시 열기 간격과 클립 캐시 예산.
     * @details 다시 열기는 장치를 잃었거나 없이 시작했을 때 기본 장치를 다시 열어 보는 백오프다(지터를 섞어 두 배씩 상한까지). 헤드폰을 다시 꽂으면 곧 붙고(첫 간격),
     *          장치가 없는 기계는 상한마다 한 번만 본다. 언리얼 AudioMixer 의 장치 스왑 재시도 · 유니티 `OnAudioConfigurationChanged` 자리다.
     */
    REFLECT()
    struct SW_API AudioSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Units = ms )
        Duration _reopenFirstDelay{}; ///< 첫 다시 열기 간격의 위 끝(ms) — 첫 시도는 [0, 이 값] 안이다

        PROPERTY( Min = 1, Units = ms )
        Duration _reopenMaxDelay{}; ///< 다시 열기 간격의 상한(ms). `_reopenFirstDelay` 이상이어야 한다(`validate`)

        /** @brief 음악을 다른 곡으로 바꿀 때 앞 곡이 사라지고 새 곡이 들어오는 시간(초)입니다. 0 이면 바로 끊고 바꾼다. */
        PROPERTY( Required, Min = 0.0, Max = 60.0, Units = s )
        Duration _musicCrossfade{};

        /**
         * @brief 디코드한 클립 캐시(`AudioClipCache`)의 예산(MB)입니다. 넘으면 재생 중이 아닌 클립을 가장 오래 안 쓴 것부터 뺀다.
         * @details 메모리 태그 예산(`EngineConfig::_memoryBudget` 의 Audio)보다 작게 둔다 — 그 나머지가 스트리밍 디코더 · 믹서 몫이다. 언리얼 `Max Cache Size` · 유니티 `UnloadUnusedAssets` 자리다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _clipCacheMegabytes{};

        /** @brief 한 프레임에 가림을 다시 측정하는 에미터 수입니다(레이 셋씩). 에미터가 더 많으면 프레임마다 돌아가며 잰다. */
        PROPERTY( Required, Min = 1, Max = 1024 )
        uint32 _occlusionChecksPerFrame{};

        /**
         * @brief 다시 열기 간격이 맞으면 true 입니다(첫 간격 > 0, 상한 >= 첫 간격). 상한이 첫 간격보다 작으면 간격이 줄어드는 백오프가 된다.
         * @details 설정 읽기(`validate`)와 설정을 직접 받는 `AudioSubsystem::initialize`(테스트가 부른다)가 이 판정 하나를 쓴다.
         */
        [[nodiscard]] bool isReopenDelayValid() const { return Duration::zero() < _reopenFirstDelay && ( _reopenMaxDelay < _reopenFirstDelay ) == false; }

        /** @brief 칸 사이 규칙을 봅니다(`EngineConfig::validate` 가 부른다). 첫 간격이 0 이하인 것은 `PROPERTY( Min = 1 )` 도 따로 알린다. */
        void validate( ValidationContext& context ) const
        {
            if ( isReopenDelayValid() )
                return;
            context.addError( "AudioSettings.ReopenMaxBelowFirst", "_audio reopen delays must be first > 0 and max >= first (first %# ms, max %# ms)", _reopenFirstDelay.toMilliseconds(),
                              _reopenMaxDelay.toMilliseconds() );
        }
    };

    /**
     * @struct RigidBodyReactionSettings
     * @brief 강체 접촉 반응(`SurfaceReactionSubsystem`)의 정책 값입니다 — 충돌 · 끌림 · 구름을 내는 문턱, 같은 짝의 반복 억제, 동시 반복 소리 수, 데칼 수.
     * @details 언리얼 Physical Material 의 Impact 문턱 · 유니티 `OnCollisionEnter` 의 relativeVelocity 문턱을 게임마다 손으로 쓰던 자리를 한 벌로 둔다.
     */
    REFLECT()
    struct SW_API RigidBodyReactionSettings
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Tooltip = "Contact start impulse (N s) at or above which an Impact reaction plays" )
        float32 _impactMinImpulse{};
        /** @brief 충격량 문턱만으로는 무거운 배 · 상자가 물결에 까딱일 때마다 입수가 난다. */
        PROPERTY( Required, Min = 0.0, Units = "m/s", Tooltip = "Fall speed at the water surface from which a body entering the water plays the Impact reaction of the water type" )
        float32 _waterEntryMinSpeed{};
        PROPERTY( Required, Min = 0.0, Units = "m/s", Tooltip = "Slip speed at the contact point from which a Slide reaction plays" )
        float32 _slideMinSpeed{};
        PROPERTY( Required, Min = 0.0, Units = "m/s", Tooltip = "Body speed along the surface from which a Roll reaction plays" )
        float32 _rollMinSpeed{};
        PROPERTY( Required, Min = 0.0, Tooltip = "Shortest time between two Impact reactions of the same body pair", Units = s )
        Duration _repeatInterval{};
        PROPERTY( Required, Min = 0.0, Max = 1.0, Tooltip = "A body rolls while the slip speed stays below this share of its speed along the surface (angular speed x radius ~ speed)" )
        float32 _rollMaxSlipRatio{};
        PROPERTY( Required, Min = 1, Max = 256, Tooltip = "Slide and Roll loop voices held at once; contacts beyond this stay silent" )
        uint32 _maxLoopVoices{};
        PROPERTY( Required, Min = 0.0, Tooltip = "Fade of a Slide or Roll loop when its contact ends", Units = s )
        Duration _loopFade{};
        PROPERTY( Required, Tooltip = "Sound parameter the loop events map to volume and pitch (contact speed in m/s)" )
        hashed_string _speedParameter{};
        PROPERTY( Required, Min = 1, Max = 1024, Tooltip = "Decals spawned at runtime (bullet holes, impact scuffs, hit blood) kept at once in a scene; the oldest is removed beyond this" )
        uint32 _maxDecals{};
        PROPERTY( Required, Min = 0.01, Units = m, Tooltip = "Projection depth of a reaction decal" )
        float32 _decalDepth{};
    };

    /** @struct TerrainSettings @brief 지형(`TerrainComponent`)의 정책 값입니다. */
    REFLECT()
    struct SW_API TerrainSettings
    {
        REFLECT_BODY();

        /**
         * @brief 높이 쓰기로 낡은 청크 메시를 한 프레임(쓰기 한 번 또는 틱 한 번)에 다시 만드는 최대 수입니다. 브러시 한 번이 닿는 청크(넷 이하)는 바로 끝나게 4 이상을 둔다.
         * @details Debug 측정으로 32 칸 청크 하나가 약 4.4 ms 이고 청크 여럿은 워커로 나눠 만든다.
         */
        PROPERTY( Required, Min = 1, Max = 1024 )
        uint32 _maxChunkMeshRebuildsPerFrame{};
    };

    /** @struct SceneTransitionSettings @brief 비동기로 읽은 씬으로 바꾸는 일(`SceneSubsystem::updateTransitions`)의 정책 값입니다. */
    REFLECT()
    struct SW_API SceneTransitionSettings
    {
        REFLECT_BODY();

        /**
         * @brief 받은 씬의 등록 · 기본값 · 스냅숏 복원 · 컴포넌트 시작과 이전 씬 내리기에 한 프레임에 쓰는 시간입니다. 넘으면 남은 일은 다음 프레임에 하고, 그동안 전환 중(`isTransitioning`)이라 로딩 화면이 남는다.
         * @details 언리얼 `s.LevelStreamingActorsUpdateTimeLimit` · `s.AsyncLoadingTimeLimit`(둘 다 5 ms)과 같은 자리지만, 게임 스레드의 한 항목이 프레임당 1 ms 를 넘지 않는 규칙에 맞춘다. 하던 하나를 마친 뒤에 멈추므로 그 하나의 몫을 남겨 1 ms 보다 작게 둔다. 줄이면 끊김이 줄고 전환이 길어진다. 결정적 실행(시나리오)은 한 프레임에 모두 한다.
         *          도는 씬에 붙은 컴포넌트의 시작 조각(`Component::continueBeginPlay`)도 프레임마다 이 시간까지만 한다.
         *          워커가 구운 지형 충돌과 계산한 식생 배치를 물리 셰이프 · 셀 배치로 만드는 일도 같다(다 만들기 전에는 옛 충돌 · 배치가 남는다).
         */
        PROPERTY( Required, Min = 1, Units = us )
        uint32 _activationBudgetMicroseconds{};
    };

    /**
     * @struct SequencerSettings
     * @brief 시퀀스 재생(컷씬)의 정책 값입니다(`SequencePlayerComponent`).
     * @details 빨리감기 동안 이벤트는 모두 쏘고(정수 틱이라 문턱을 건너뛰지 않는다), 자막은 벽시계 길이(구간 ÷ 속도)로 올리고, 소리 구간은 음 높이를 그대로 둔 채
     *          구간이 끝나면 멈춘다(늘이기 · 피치 이동 없음 — 언리얼 시퀀서도 재생 속도에 소리를 늘이지 않는다).
     */
    REFLECT()
    struct SW_API SequencerSettings
    {
        REFLECT_BODY();

        /** @brief 빨리감기 입력(`Cutscene.FastForward`)을 누르는 동안 재생 속도에 곱하는 배율입니다. */
        PROPERTY( Min = 1.0 )
        float32 _fastForwardRate{};
    };

    /**
     * @struct SubtitleSettings
     * @brief 자막 서비스(`UISubtitleSubsystem::configure`)의 표시 규칙입니다 — 동시에 보이는 줄 수, 최소 표시 시간, 읽기 속도, 크기 설정 배율.
     * @details Xbox Accessibility Guidelines(XAG 104)의 자막 항목 — 한 번에 많은 줄을 쌓지 않고, 읽을 시간을 주고, 크기를 고르게 한다 — 을 데이터로 둔다.
     *          언리얼 `USubtitleManager` 는 같은 값을 코드 상수로 두지만, 여기서는 정책 값이라 설정 파일이 정하고 없으면 자막 서비스 기동이 오류로 멈춘다.
     */
    REFLECT()
    struct SW_API SubtitleSettings
    {
        REFLECT_BODY();

        /** @brief 한 줄이 보이는 최소 시간(초)입니다. 짧은 대사 · 빨리 끝난 음성도 이만큼은 읽게 둔다. */
        PROPERTY( Min = 0.1, Units = s )
        Duration _minDisplay{};

        /** @brief 글자(코드 포인트) 하나의 읽기 시간(초)입니다. 읽기 시간은 max( 최소 표시 시간, 글자 수 × 이 값 ) 이다. */
        PROPERTY( Min = 0.001, Units = s )
        Duration _readingPerCharacter{};

        /** @brief 동시에 보이는 자막 줄 수입니다. 넘치는 줄은 대기열에서 자리를 기다린다. 자막 화면 문서에 `Line<n>` 자리가 그만큼 있어야 한다. */
        PROPERTY( Min = 1, Max = 8 )
        uint32 _maxVisibleLineCount{};

        /** @brief 크기 설정 칸 수입니다 — 사용자 설정 `accessibility.subtitleSize` 의 선택지(작게 · 보통 · 크게)와 같다. */
        static constexpr uint32 kSizeSettingCount = 3;

        /** @brief 크기 설정(`gv_subtitleSize` — 작게 · 보통 · 크게 순)마다 문서 글 크기에 곱하는 배율입니다. 칸 수는 형식이 정한다(선택지 셋). 범위 밖 설정은 가까운 끝 값이다. */
        PROPERTY( Min = 0.01 )
        float32 _arrSizeScale[kSizeSettingCount]{};
    };

    /**
     * @struct CharacterMeshCacheSettings
     * @brief 캐릭터 외형의 정책 값입니다 — 구운 · 합친 메시 캐시(`AppearanceBakedMeshCache`)의 크기와, 갈아입기에 한 프레임에 쓰는 시간. 캐시가 넘으면 그리는 쪽이 없는 차림을 가장 오래 안 쓴 것부터 뺀다.
     * @details `EngineConfig` 는 호스트 전용 서비스라 게임 모듈(GameFramework)이 못 본다 — 이 조각만 게임에 보이는 서비스로 따로 건다(`ConfigSubsystem`, 자리는 `EngineConfig::_characterMeshCache`).
     *          메모리 태그 예산(`EngineConfig::_memoryBudget` 의 Mesh)보다 작게 둔다. 캐시가 원본 메시도 쥐어 씬을 바꿔도 같은 차림을 다시 짓지 않는다 — 언리얼 Mutable 결과 캐시 · DDC 자리다.
     */
    REFLECT()
    struct SW_API CharacterMeshCacheSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _budgetMegabytes{}; ///< 캐시 예산(MB). 0 이면(키가 없다) 캐시가 처음 남길 때 오류로 멈춘다
        /**
         * @brief 이미 입은 캐릭터의 다시 조립과 지은 메시 걸기에 게임 스레드가 한 프레임에 쓰는 시간입니다. 넘으면 남은 캐릭터는 지난 차림을 그린 채 다음 프레임을 기다린다.
         * @details 언리얼 Mutable 도 캐릭터 갱신을 줄 세워 여러 프레임에 나눠 건다. 하나가 이보다 길어도 프레임마다 하나는 한다. 결정적 실행(시나리오)은 한 프레임에 모두 한다.
         */
        PROPERTY( Required, Min = 1, Units = us )
        uint32 _frameBudgetMicroseconds{};

        SW_SUBSYSTEM_SLOT_WITH( CharacterMeshCacheSettings, const CharacterMeshCacheSettings, SubsystemSlot, Required, GameVisible );
    };

    /**
     * @struct MinigameSettings
     * @brief 미니게임 흐름(`MinigameSubsystem`)의 정책 값입니다 — 미니게임 안에서 또 미니게임으로 들어가는 쌓기의 깊이 한도.
     * @details `EngineConfig` 는 호스트 전용 서비스라 게임 모듈(GameFramework)이 못 본다 — 이 조각만 게임에 보이는 서비스로 따로 건다(`CharacterMeshCacheSettings` 와 같은 길).
     *          칸마다 덮인 씬의 스냅숏을 쥐므로 깊이가 메모리를 정한다. 언리얼 · 유니티에는 미니게임 스택이 없고 게임마다 정한다(용과 같이의 가게 안 오락기 · 마리오 파티의 연속은 2 단).
     */
    REFLECT()
    struct SW_API MinigameSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        uint32 _stackDepthLimit{}; ///< 쌓을 수 있는 미니게임 칸 수. 0 이면(키가 없다) 진입이 오류로 진다 — 기본값으로 메우지 않는다
        PROPERTY( Min = 0.1, Units = s )
        Duration _subLevelReady{}; ///< 넷 세션의 서버가 하위 레벨 미니게임을 짓기 전에 클라이언트가 맵을 다 읽기를 기다리는 한도(초) — 답하지 않는 연결 하나가 서버를 붙잡지 못한다. 0 이면(키가 없다) 세션 중 진입이 오류로 진다

        SW_SUBSYSTEM_SLOT_WITH( MinigameSettings, const MinigameSettings, SubsystemSlot, Required, GameVisible );
    };

    /**
     * @struct FileServeSettings
     * @brief 장치가 PC 의 팩 폴더를 받는 개발 전용 전송(`-fileserve=<주소>` — `FileServeContentSource` + 평문 HTTP 클라이언트 `PlainHTTPClient`)의 한도입니다.
     * @details 응답은 PC 쪽 서버(`py -3 -m Scripts pack-file-server`)가 보내지만 믿지 않는다 — 머리말 · 본문 상한과 요청 시한이 넘치면 그 요청은 실패다(언리얼 `HttpMaxContentLength` · 요청 시한 자리).
     *          본문 상한은 받는 구간(`FileServeContentSource::kChunkBytes`, 1 MiB) 이상이어야 한다 — 아니면 기동(`AndroidMain`)이 멈춘다. 배포 구성은 이 전송을 짓지 않는다.
     */
    REFLECT()
    struct SW_API FileServeSettings
    {
        REFLECT_BODY();

        PROPERTY( Min = 256 )
        uint32 _maxResponseHeaderBytes{}; ///< 상태 줄 + 헤더(빈 줄까지)의 바이트 상한 — chunked 의 구간 머리 · 트레일러에도 같은 상한
        PROPERTY( Min = 1 )
        uint32 _maxResponseBodyBytes{}; ///< 본문 바이트 상한(Content-Length · chunked 합 · 닫힘까지 모두)
        PROPERTY( Min = 1, Max = 600000, Units = ms )
        Duration _requestTimeout{}; ///< 잇기부터 응답 끝까지의 시한(요청 하나, 10 분까지 — 기다림 함수의 int32 ms 안)
    };

    /**
     * @struct TextureStreamingSettings
     * @brief 텍스처 밉 스트리밍의 정책 값입니다 — 렌더 스레드의 프레임당 제출 수, 위쪽 밉 풀 예산, 올리고 내리는 판단(`TextureStreamingPolicy`)의 값이 한 곳에 있다.
     * @details 언리얼 `r.Streaming.*`(PoolSize · MaxNumTexturesToStreamPerFrame) · 유니티 `QualitySettings.streamingMipmaps*` 자리다.
     */
    REFLECT()
    struct SW_API TextureStreamingSettings
    {
        REFLECT_BODY();

        /** @brief 렌더 스레드가 한 프레임에 새로 제출하는 비동기 텍스처 로드 수의 상한입니다(`TextureCache::completePendingLoads` — 한꺼번에 도착한 수백 장이 한 프레임을 늘리지 않게). */
        PROPERTY( Min = 1 )
        uint32 _uploadsPerFrame{};

        /** @brief 렌더 스레드가 한 프레임에 새로 제출하는 위쪽 밉 업로드 수의 상한입니다(`TextureCache::updateStreaming` — 텍스처 하나가 밉 사슬 전부라 첫 로드보다 무겁다). */
        PROPERTY( Min = 1 )
        uint32 _upgradesPerFrame{};

        /**
         * @brief 밉 스트리밍이 위쪽 밉으로 올린 텍스처 바이트 합의 상한(MB)입니다(`TextureStreamingPool` · `TextureStreamingPolicy` — 언리얼 `r.Streaming.PoolSize`).
         * @details 메모리 태그 예산(`EngineConfig::_memoryBudget` 의 Texture — 모든 텍스처의 경고선)보다 작게 둔다. 그 나머지가 아래쪽 밉 · 렌더 텍스처 · CPU 텍스처 몫이다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _poolMegabytes{};

        /**
         * @brief OS 가 메모리가 곧 바닥난다고 알린 뒤(`MemoryPressureLevel::Critical`)의 풀 상한(MB)입니다. `_poolMegabytes` 보다 크면 효과가 없습니다.
         * @details 회복 알림이 없어 게임 인스턴스가 끝날 때까지 남는다. 데스크톱은 통지를 내지 않아 닿지 않는다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _memoryPressurePoolMegabytes{};

        /**
         * @brief 위쪽 밉을 범위로 읽는 중이거나 읽어 제출을 기다리는 바이트 합의 상한(MB)입니다(`TextureCache::updateStreaming`, 대기 줄은 바이트를 쥐지 않는다).
         * @details 유니티 `QualitySettings.streamingMipmapsMaxFileIORequests` 자리를 바이트로 잰다(텍스처마다 크기가 달라 수보다 바이트가 RAM 을 묶는다). 하나가 이보다 크면 혼자일 때만 읽는다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _maxMegabytesInFlight{};

        /** @brief 화면 크기를 알리지 않은 지 이만큼 지난 텍스처는 필요 없는 것으로 본다 — 예산을 넘으면 가장 먼저 내리고, 다시 보일 때까지 올리지 않는다(`TextureStreamingPolicy`). */
        PROPERTY( Min = 1 )
        uint32 _idleFramesBeforeRelease{};

        /**
         * @brief 텍스처 하나의 밉을 바꾼 뒤 다시 바꾸기까지의 최소 프레임 수입니다(`TextureStreamingPolicy` — 경계에서 올렸다 내렸다를 되풀이하지 않게, R6-6).
         * @details 언리얼 텍스처 스트리머가 밉을 바꾼 텍스처를 잠시 다시 고르지 않는 자리다. 바이트는 이 동안에도 예산에 센다.
         */
        PROPERTY( Min = 1 )
        uint32 _minFramesBetweenChanges{};

        /** @brief 올리기는 예산에서 이 비율(%)만큼 여유를 남긴 선까지만 한다 — 내리기는 예산을 넘을 때라 그 사이가 흔들림을 막는 띠다(`TextureStreamingPolicy`, R6-6). */
        PROPERTY( Min = 0, Max = 50, Meta = "Units=%" )
        uint32 _promoteBudgetMarginPercent{};
    };

    /**
     * @struct SkyLightSettings
     * @brief 스카이 라이트(하늘을 거칠기 단계마다 걸러 프로브 밖 환경광으로 쓰는 것 — `SkyLightCache`)의 정책 값입니다.
     * @details 언리얼 Sky Light 의 Cubemap Resolution · Real Time Capture, 유니티 Environment Reflections 의 Resolution, Godot Sky 의 Radiance Size · Process Mode 자리다.
     *          거르기는 CPU 가 하늘이 바뀐 프레임에만 한다 — 비용은 한 변² × (단계 수 − 1) × 표본 수에 비례한다.
     */
    REFLECT()
    struct SW_API SkyLightSettings
    {
        REFLECT_BODY();

        /** @brief 옥타헤드럴 한 변 텍셀 수입니다(`ReflectionProbeAsset::kMinResolution` ~ `kMaxResolution`). 단계마다 같은 크기다. */
        PROPERTY( Min = 4, Max = 256 )
        uint32 _resolution{};

        /** @brief 거칠기 단계 수입니다 — 단계 l 의 거칠기는 l / (단계 수 − 1) 이다(`ReflectionProbeAsset::kMinLevelCount` ~ `kMaxLevelCount`). */
        PROPERTY( Min = 2, Max = 8 )
        uint32 _levelCount{};

        /** @brief 거친 단계의 텍셀 하나를 만드는 GGX 중요도 표본 수입니다(거르기 컴퓨트 reflection_filter.hlsl 이 쓴다). */
        PROPERTY( Min = 1 )
        uint32 _filterSampleCount{};

        /**
         * @brief 거르기 원본의 밉 수 상한입니다(밉 0 포함 — `OctahedralRadianceMap::buildMips`). 표본마다 pdf 로 이 사슬의 밉을 골라 적은 표본으로 잡음 없이 거른다(filtered importance sampling).
         * @details 1 이면 밉 0 만 읽는 보통 중요도 표본이다. 원본 한 변이 홀수 · 1 이 되면 거기서 멈춘다 — 언리얼 · 유니티는 큐브맵 밉 전부를 쓴다.
         */
        PROPERTY( Min = 1, Max = 11 )
        uint32 _filterMipCount{};

        /**
         * @brief 같은 하늘의 값이 바뀔 때(시간대 · 날씨) 다시 거르기까지의 최소 프레임 수입니다. 처음 보는 하늘은 기다리지 않고 그 프레임에 거른다.
         * @details 언리얼 Real Time Capture 가 캡처를 여러 프레임에 나눠 주기를 두는 자리다 — 해가 프레임마다 조금씩 움직여도 이 간격에 한 번만 거른다.
         */
        PROPERTY( Min = 1 )
        uint32 _captureIntervalFrames{};

        /**
         * @brief 해 방향만 바뀐 하늘을 다시 거르는 각입니다(글은 도) — 지난 캡처의 해와 이보다 덜 벌어졌으면 같은 하늘로 본다(나머지 값이 바뀌면 이 값과 상관없이 다시 거른다).
         * @details 대기 하늘의 캡처는 하늘 보기 LUT 와 같은 식의 CPU 거울(`SkyAtmosphere::evaluateScattering`)이라 비용이 해 방향마다 든다. 언리얼 Sky Light Real Time Capture 가 해가
         *          조금 움직인 프레임을 다시 캡처하지 않는 자리다. 0 이면 간격마다 해가 움직인 만큼 다시 거른다.
         */
        PROPERTY( Min = 0.0, Max = 45.0 )
        Radians _captureSunAngle;
    };

    /**
     * @struct SkyCloudSettings
     * @brief 볼륨 구름(`SkyCloudMode::Volumetric`)의 품질 값입니다. 품질 단계(RenderQuality.json)와 플랫폼 층(Config/Platform)이 덮습니다.
     * @details 언리얼 `r.VolumetricCloud` · `r.VolumetricCloud.ViewRaySampleMaxCount`, 유니티 HDRP Volumetric Clouds 의 품질 칸 자리다.
     */
    REFLECT()
    struct SW_API SkyCloudSettings
    {
        REFLECT_BODY();

        /** @brief 볼륨 구름을 그립니다. 끄면 볼륨 구름을 고른 하늘도 평면 구름(`SkyCloudMode::Layer`)으로 그린다 — 레이마치 패스 · 기록이 없다(모바일 · 웹 · 낮은 품질). */
        PROPERTY()
        bool _bVolumetric{};

        /** @brief 시선마다 걷는 걸음 수입니다. 비용이 이것에 비례한다. */
        PROPERTY( Min = 1, Max = 128 )
        uint32 _viewStepCount{};

        /** @brief 여러 번 산란을 어림하는 옥타브 수입니다 — 많을수록 두꺼운 구름의 속 · 바닥까지 빛이 닿는다. 상한은 셰이더의 `kCloudMaxScatterOctaves` 다. */
        PROPERTY( Min = 1, Max = 8 )
        uint32 _scatterOctaveCount{};

        /** @brief 시간 누적의 기록 비율입니다 — 클수록 잡음이 적고 바람 · 빛의 변화가 늦게 따라온다. 1 이면 이번 걸음이 들지 않으므로 1 미만이다. */
        PROPERTY( Min = 0.0, Max = 0.98 )
        float32 _historyWeight{};

        /**
         * @brief 레이마치 첨부(SkyCloudColor)의 해상도 나눗수입니다 — 1 전 해상도 · 2 반 · 4 네 분의 1. 비용이 이것의 제곱에 반비례한다.
         * @details 낮은 해상도는 시간 누적(기록 비율 `_historyWeight` · 텍셀 안 자리 비킴)과 스카이 패스의 쌍선형 업샘플이 되살린다(언리얼 `r.VolumetricCloud.DownSampleFactor`, HDRP Volumetric Clouds 의 Half/Quarter 자리).
         *          첨부의 크기는 파이프라인 XML 이 아니라 이 값이 정한다(그림자 맵 크기를 렌더 설정이 정하는 것과 같다 — `FrameViewResources`).
         */
        PROPERTY( Min = 1, Max = 4 )
        uint32 _resolutionDivisor{};
    };

    /**
     * @struct VolumetricFogSettings
     * @brief 볼륨 안개(froxel, `FogComponent` 의 Volumetric)의 품질 값입니다. 품질 단계(RenderQuality.json)와 플랫폼 층(Config/Platform)이 덮습니다.
     * @details 언리얼 `r.VolumetricFog.HistoryWeight` · 유니티 HDRP Fog 의 Denoising 자리다. froxel 격자 크기는 셰이더 첨부 배치라 binding_slots.h 11 절이 원천이다(`RenderSettings` 머리말).
     */
    REFLECT()
    struct SW_API VolumetricFogSettings
    {
        REFLECT_BODY();

        /**
         * @brief 볼륨 안개를 그립니다. 끄면 Volumetric 을 켠 안개도 평범한 안개로 그린다(froxel 패스 · 기록이 없고 오류도 없다, `FogVolumeState::Disabled`).
         * @details 언리얼 `r.VolumetricFog`(모바일 장치 프로필이 끈다) 자리다. 이 칸이 꺼진 층은 파이프라인에 froxel 패스가 없어도 씬 쿠킹이 받는다(`RenderSettings::isFeatureScaledOff`).
         */
        PROPERTY()
        bool _bVolumetric{};

        /** @brief 시간 누적의 기록 비율입니다 — 클수록 지터 잡음이 적고 빛 · 그림자의 변화가 늦게 따라온다. 1 이면 이번 표본이 들지 않으므로 1 미만이다. */
        PROPERTY( Required, Min = 0.0, Max = 0.98 )
        float32 _historyWeight{};

        /** @brief froxel 하나가 방향광 그림자 맵을 읽는 횟수입니다(조각 깊이를 따라 나눈 자리). 0 이면 그림자를 읽지 않는다. 비용이 이것에 비례한다. */
        PROPERTY( Required, Min = 0, Max = 4 )
        uint32 _shadowSampleCount{};

        /** @brief froxel 주입이 한 프레임에 읽는 지역 안개 볼륨(`LocalFogVolumeComponent`)의 상한입니다 — 주 시점 화면에 걸린 것을 등록 순서로 이만큼. 넘친 볼륨은 그리지 않는다(경고 한 번). */
        PROPERTY( Required, Min = 0, Max = 64 )
        uint32 _maxLocalVolumeCount{};
    };

    /**
     * @struct ProbeVisibilitySettings
     * @brief 프로브 GI 의 빛샘 막기 계수입니다 — 소비 셰이더(lighting.hlsli `LightData::sampleProbeVolume`)가 이웃 프로브 여덟의 가중에 쓴다. 쿠킹 define `SW_PROBE_*` 로 간다.
     * @details DDGI(RTXGI · Adria) 모양이다: 표면 위치를 노멀 · 시선 쪽으로 띄우고(자기 그림자 바이어스), 표면 뒤에 있는 프로브를 코사인으로 줄이고(뒷면 가중),
     *          실시간 볼륨은 프로브마다의 거리 모먼트로 체비쇼프 가시성을 곱한다(벽 너머 프로브가 0 에 가깝다). 언리얼 Lumen 은 스크린 프로브 · 표면 캐시라 이 자리가 없고,
     *          유니티 APV 의 Virtual Offset · 누수 감소(Leak Reduction) · Godot SDFGI 의 프로브 가림이 같은 자리다. C++ 가중 식은 `ProbeVisibility` 다(테스트가 본다).
     */
    REFLECT()
    struct SW_API ProbeVisibilitySettings
    {
        REFLECT_BODY();

        /** @brief 표면을 노멀 쪽으로 띄우는 거리 — 볼륨의 가장 짧은 프로브 간격에 대한 비율입니다(`SW_PROBE_NORMAL_BIAS`). */
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _normalBias{};

        /** @brief 표면을 카메라 쪽으로 띄우는 거리 — 볼륨의 가장 짧은 프로브 간격에 대한 비율입니다(`SW_PROBE_VIEW_BIAS`). */
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _viewBias{};

        /** @brief 표면 뒤 프로브의 가중 하한(0 ~ 1)입니다 — 프로브 쪽이 노멀과 반대면 이 값, 노멀 쪽이면 1 이다(`SW_PROBE_BACKFACE_FLOOR`). 0 이면 뒤 프로브만 있는 곳이 검어진다. */
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _backfaceFloor{};

        /** @brief 체비쇼프 가시성의 지수입니다 — 클수록 벽 너머 프로브를 세게 자른다(DDGI 의 세제곱이 3, `SW_PROBE_CHEBYSHEV_EXPONENT`). */
        PROPERTY( Min = 1.0, Max = 8.0 )
        float32 _chebyshevExponent{};
    };

    /** @brief 메모리 태그 예산 한 줄입니다(`MemoryBudgetSettings::_mapBudget` 의 값, 키가 태그 이름). 모르는 태그 · 대소문자만 다른 같은 태그 · 0 이하 크기는 `MemoryBudgetSettings::validate` 가 거절한다. */
    REFLECT()
    struct SW_API MemoryBudgetEntry
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Budget in MiB, greater than 0. One [MemoryBudget] warning when it is exceeded" )
        float64 _megabytes{ 0.0 };
    };

    /**
     * @struct MemoryBudgetSettings
     * @brief 메모리 태그 예산 표입니다(`MemoryBudgetSubsystem` 가 프로파일러에 건다). 언리얼 LLM 의 태그별 예산(플랫폼 .ini) 자리다.
     * @details 표인 까닭은 플랫폼 덮어쓰기가 태그 하나의 예산만 바꾸게 하려는 것이다(배열은 통째로 바뀐다). 옛 배열 꼴(`_listBudget`)은 모르는 키로 거절된다.
     */
    REFLECT()
    struct SW_API MemoryBudgetSettings
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Memory tag name (MemoryTag: Texture, Mesh, Audio, Animation, Physics, Navigation, Scene, UI, Script ... case-insensitive) -> budget. Tags without a line have no budget (no warning)" )
        map<string, MemoryBudgetEntry> _mapBudget;

        /** @brief 모르는 태그 이름 · 같은 태그 두 번 · 0 이하 크기를 거절합니다. 까닭의 대상은 항목이다. */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @struct RenderSettings
     * @brief 렌더러 정책 값입니다(감사 RN-16 — C++ 상수에 흩어졌던 렌더 정책을 이 한 자리로 옮긴다. 언리얼 `r.*` 콘솔 변수의 바탕 층 · 유니티 SRP 에셋 자리).
     * @details 셰이더가 읽는 값은 쿠킹 define 한 경로로만 간다(`ShaderCompiler::appendEngineDefines` — 도구 지문에 섞여 값이 바뀌면 셰이더 캐시가 함께 낡는다).
     *          C++ 가 읽는 값은 부르는 쪽이 이 구조체를 인자로 넘긴다. 셰이더 버퍼 배치를 정하는 상수(라이트 그리드 16x9x24 · 프레임 라이트 상한 1024)는
     *          binding_slots.h 한 곳이 C++ · HLSL 의 공통 원천이고 groupshared 크기 · 스레드 수를 컴파일 때 검사하므로 여기 두지 않는다.
     */
    REFLECT()
    struct SW_API RenderSettings
    {
        REFLECT_BODY();

        /**
         * @brief 빌더 스레드를 쓰지 않는 백엔드(GL)에서 렌더 스레드가 한 프레임에 머티리얼 PSO 를 만드는 시간 예산(µs)입니다(`FramePSOManager::pollMaterialPSOBuilds`).
         * @details 줄이 있으면 예산과 상관없이 최소 하나는 만든다. 언리얼 `r.ShaderPipelineCache.BatchTime` 자리다.
         */
        PROPERTY( Min = 1, Units = us )
        uint32 _psoBuildBudgetMicroseconds{};

        /**
         * @brief 화면에서 사라진 배치 종류(굴절 · 왜곡)를 그 패스를 빼기 전에 "보였다" 로 붙잡는 프레임 수입니다(`PassVisibilityReadback`).
         * @details GPU 컬링 되읽기는 몇 프레임 늦다. 이 시간 동안 붙잡아 화면 가장자리를 오가는 물체가 패스를 켰다 껐다 하지 않게 한다(Spartan 엔진은 30 프레임).
         */
        PROPERTY( Min = 1, Meta = "Units=frames" )
        uint32 _passVisibilityHoldFrames{};

        /** @brief 방향광 캐스케이드 분할에서 로그 분할의 몫(0 = 균등, 1 = 로그) — GPU Gems 3 실용 분할(언리얼 CascadeDistributionExponent · 유니티 분할 비율 자리). */
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _shadowCascadeSplitLambda{};

        /** @brief 점광 · 스폿 그림자의 깊이 바이어스(텍셀 수) — 원근 칸은 텍셀 크기가 거리에 비례하므로 셰이더가 거리를 곱한다(`FrameShadowData::populateLocalShadows`). */
        PROPERTY( Min = 0.0 )
        float32 _shadowLocalDepthBiasTexels{};

        /**
         * @brief 점광 · 스폿 그림자 칸 한 변의 하한(텍셀)입니다(`LocalShadowAtlas::build` — 화면에서 작은 빛 · 칸이 넘치는 프레임에 칸을 반씩 줄이되 이 아래로는 줄이지 않는다, 감사 RN-4).
         * @details 유니티 URP 추가 광 그림자 해상도 단계의 가장 낮은 칸 자리다. 이 아래로 줄이면 칸 가장자리 여유(PCF 3 텍셀)가 칸을 다 먹는다.
         */
        PROPERTY( Min = 16 )
        uint32 _shadowLocalMinTileResolution{};

        /**
         * @brief 점광 · 스폿 그림자 타일마다 따로 둘 그림자 컬링 슬롯의 상한입니다(감사 RN-5). 점광은 큐브 면 여섯이 슬롯 여섯을 쓴다. 넘는 타일은 합친 그림자 칸을 쓴다.
         * @details 슬롯 하나가 인스턴스 수만큼의 가시 목록 · 간접 인자 버퍼를 가지므로 메모리와 디스패치 수의 상한이다. 언리얼 · 유니티는 그림자 절두체(큐브 면)마다 컬링한다.
         */
        PROPERTY( Min = 0 )
        uint32 _shadowLocalCullSlotLimit{};

        /** @brief TAA 기록 비율 — 화면이 그대로인 곳의 누적 정도(taa.hlsl `SW_TAA_HISTORY_WEIGHT` 쿠킹 define). 1 이면 이번 그림이 들지 않으므로 1 미만이어야 한다. */
        PROPERTY( Min = 0.0, Max = 0.99 )
        float32 _taaHistoryWeight{};

        /**
         * @brief TAA 기록 비율의 하한 — 빠르게 움직이거나 기록을 믿기 어려운 픽셀의 누적 정도(taa.hlsl `SW_TAA_MIN_HISTORY_WEIGHT`). `_taaHistoryWeight` 이하여야 한다.
         * @details 블렌드는 기록 신뢰도(클리핑 전후 휘도 차) · 화면 속도로 이 값과 `_taaHistoryWeight` 사이를 고른다(`TemporalMath::computeHistoryWeight` — temporal_math.hlsli, Adria · Playdead TAA 의 feedback min · max).
         */
        PROPERTY( Min = 0.0, Max = 0.99 )
        float32 _taaMinHistoryWeight{};

        /// @brief 시간 업스케일 렌더 배율의 하한입니다(언리얼 `r.ScreenPercentage` 의 TSR 권장 하한 50 % 아래까지 둔다 — 그 아래는 표본이 모자라 흐리다).
        static constexpr float32 kMinTemporalUpscaleRenderScale = 0.25f;
        /**
         * @brief 시간 업스케일(TAAU)의 렌더 해상도 배율 — 장면을 출력 해상도 × 이 값으로 그리고 TAA 가 출력 해상도로 키운다(언리얼 1 차 화면 배율 `r.ScreenPercentage` 와 TAAU).
         * @details 1 이면 두 해상도 공간이 같아 업스케일 없이 지금과 같은 경로다. 출력 공간 첨부(`RenderPassAttachment::_resolutionSpace`)를 선언한 파이프라인(디퍼드)에만 든다.
         *          값이 없거나 범위 밖이면 멈춘다(`FrameViewResources::getTemporalUpscaleRenderScale`). 품질 단계(RenderQuality.json)가 낮을수록 작게 둔다(언리얼 확장성 단계와 같은 자리).
         */
        PROPERTY( Min = 0.25, Max = 1.0 )
        float32 _temporalUpscaleRenderScale{};

        /** @brief TAA 분산 클리핑 폭 γ — YCoCg 이웃 평균 ± γσ 상자로 기록을 자른다(taa.hlsl `SW_TAA_VARIANCE_CLIP_GAMMA`, Salvi 2016 은 1 · 언리얼은 1 근처). 작을수록 고스팅이 줄고 깜빡임이 는다. */
        PROPERTY( Min = 0.1, Max = 4.0 )
        float32 _taaVarianceClipGamma{};

        /** @brief 이 화면 속도(px/프레임) 이상이면 TAA 기록 비율이 하한까지 내려간다(taa.hlsl `SW_TAA_VELOCITY_REJECT_PIXELS`). 0 보다 커야 한다. */
        PROPERTY( Min = 0.01 )
        float32 _taaVelocityRejectPixels{};

        /** @brief 반투명 · 입자의 덮임(알파)이 이 값 이상이면 뒤 표면 대신 그 속도를 화면 속도에 쓴다(`SW_TAA_TRANSLUCENT_VELOCITY_OPACITY`, HDRP 반투명 속도의 알파 문턱과 같은 자리). */
        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _taaTranslucentVelocityOpacity{};

        /**
         * @brief 자동 노출 히스토그램에서 버리는 어두운 쪽 몫(%, auto_exposure.hlsl `SW_AUTO_EXPOSURE_LOW_PERCENT`). 남은 구간의 평균 로그 휘도로 노출을 정한다.
         * @details 언리얼 Auto Exposure Histogram 의 Low Percent · High Percent 자리다 — 화면 대부분이 하늘이거나 검은 띠가 있는 장면에서 평균이 끝으로 끌리지 않는다.
         */
        PROPERTY( Min = 0.0, Max = 100.0 )
        float32 _autoExposureLowPercent{};

        /** @brief 자동 노출 히스토그램에서 남기는 위 끝(%, `SW_AUTO_EXPOSURE_HIGH_PERCENT`) — 이보다 밝은 몫(하이라이트 · 광원)은 버린다. `_autoExposureLowPercent` 보다 커야 한다. */
        PROPERTY( Min = 0.0, Max = 100.0 )
        float32 _autoExposureHighPercent{};

        /** @brief 자동 노출 히스토그램이 덮는 log2 휘도의 아래 끝(`SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MIN`, 언리얼 Histogram Log Min). 이보다 어두운 텍셀은 첫 칸에 든다. */
        PROPERTY()
        float32 _autoExposureHistogramLogMin{};

        /** @brief 자동 노출 히스토그램이 덮는 log2 휘도의 위 끝(`SW_AUTO_EXPOSURE_HISTOGRAM_LOG_MAX`). 아래 끝보다 커야 한다. 이보다 밝은 텍셀은 끝 칸에 든다. */
        PROPERTY()
        float32 _autoExposureHistogramLogMax{};

        /**
         * @brief 한 프레임에 자리를 받는 추가 뷰(캡처 카메라 · 화면 사각형 · 에디터 씬 뷰)의 수입니다. 넘치면 스케줄러가 보이는 뷰 · 늦은 뷰 먼저 준다(`RenderViewScheduler`).
         * @details 뷰마다 컬링 슬롯 둘 · 상수 버퍼 · 트랜지언트 풀이 하나씩 든다. 상한은 `kExtraRenderViewCapacity`(RenderView.h)와 같다 — 범위 밖이면 첫 프레임이 멈춘다(`RenderViewCollector::getMaxExtraViewCount`).
         */
        PROPERTY( Min = 1, Max = 32 )
        uint32 _maxExtraViewCount{};

        /**
         * @brief 한 프레임에 그리는 미리보기 씬 뷰(에디터 툴 창)의 수입니다. 0 이면 보이는 뷰를 모두 매 프레임 그린다. 넘치면 가장 오래 기다린 뷰부터 돌아가며 그린다(`RenderPacketBuilder::ScenePreviews`).
         * @details 미리보기 하나가 주 화면만 한 렌더 스레드 비용이라 창 수만큼 프레임이 길어진다. 언리얼 에디터가 실시간이 아닌 뷰포트를 프레임마다 하나씩 다시 그리는 자리다.
         *          처음 보인 뷰와 타깃이 바뀐 뷰(창 크기 조절)는 이 수와 상관없이 그 프레임에 그린다 — 빈 타깃이 보이지 않게 한다.
         *          렌더러를 새로 세우는 미리보기 씬만 첫 그림이 몇 프레임 늦다 — 세우기 · 첫 업로드 · 첨부 하나씩 · 버퍼 · 첫 그리기를 한 프레임에 이 수만큼만 한다(`OffscreenSceneRenderers::executePreview`).
         */
        PROPERTY( Required, Min = 0 )
        uint32 _maxPreviewViewsPerFrame{};

        /**
         * @brief 미리보기 씬 뷰 하나를 1 초에 그리는 상한(Hz)입니다. 0 이면 상한이 없다. 미룬 프레임의 타깃은 지난 그림을 든다(`RenderPacketBuilder::ScenePreviews`).
         * @details 주 화면이 이보다 빨리 돌 때 미리보기까지 프레임마다 다시 그리지 않게 한다. 에디터 창의 그림은 화면 갱신률보다 잦아도 보이지 않는다.
         */
        PROPERTY( Required, Min = 0.0 )
        float32 _maxPreviewUpdateRate{};

        /**
         * @brief 씬 메시 정점 풀(`GPUMeshVertexPool`)의 정점 상한입니다. 인덱스 상한은 이 값의 세 배다. 넘친 메시는 자기 버퍼로 그린다(멀티 드로우에 묶이지 않는다).
         * @details 4M 정점 × 44 바이트(Packed — 위치 12 + 속성 32) = 176MB, 인덱스 12M × 4 바이트 = 48MB 다. 메모리 태그 예산(`EngineConfig::_memoryBudget`)과 함께 정한다.
         */
        PROPERTY( Required, Min = 65536, Max = 268435456 )
        uint32 _meshPoolMaxVertices{};

        /**
         * @brief 변형 메시 풀(`GPUDeformPool`)의 결과 정점 상한입니다. 넘친 메시는 그리지 않는다(오류) — 언리얼 `r.SkinCache.SceneMemoryLimitInMB` 자리다.
         * @details 모자라면 어느 뷰의 절두체에도 없는 스킨 칸이 먼저 빠지고 그것은 오류가 아니다. 상한은 화면에 든 스킨 칸의 정점 합에 걸린다.
         */
        PROPERTY( Required, Min = 65536, Max = 268435456 )
        uint32 _meshDeformPoolMaxVertices{};

        /** @brief 텍스처 밉 스트리밍 설정입니다(프레임당 제출 수 · 풀 예산 · 내리기까지의 유휴 프레임 — `TextureStreamingSettings`). 스트리밍 값은 이 칸 한 곳이다. */
        PROPERTY()
        TextureStreamingSettings _textureStreaming{};

        /** @brief 스카이 라이트 설정입니다(거르기 크기 · 단계 수 · 표본 수 · 다시 거르는 간격 — `SkyLightSettings`). */
        PROPERTY()
        SkyLightSettings _skyLight{};

        /**
         * @brief 비 가림 맵(`RainOcclusionComponent`)의 한 변 텍셀 수입니다. 0 이면 맵이 없다(표면은 어디서나 젖고, 맵을 읽는 GPU 강수는 가려지지 않는다).
         */
        PROPERTY( Min = 0, Max = 2048 )
        uint32 _rainOcclusionResolution{};

        /** @brief 볼륨 구름의 품질입니다(켬 · 걸음 수 · 기록 비율 — `SkyCloudSettings`). */
        PROPERTY()
        SkyCloudSettings _skyClouds{};

        /** @brief 볼륨 안개의 품질입니다(켬 · 기록 비율 · 그림자 표본 수 — `VolumetricFogSettings`). */
        PROPERTY()
        VolumetricFogSettings _volumetricFog{};

        /**
         * @brief 이 층이 피사계 심도 · 모션 블러를 그리는지입니다. 끈 층은 파이프라인에 그 패스가 있어도 돌리지 않고(`RenderFrameSettings::capture`), 패스가 없어도 씬 쿠킹이 받는다.
         * @details 언리얼 모바일 장치 프로필의 `r.DepthOfFieldQuality=0` · `r.MotionBlurQuality=0` 자리다(Android 층이 끈다). 판정은 `isFeatureScaledOff` 하나다.
         */
        PROPERTY()
        bool _bDepthOfField{};
        PROPERTY()
        bool _bMotionBlur{};

        /**
         * @brief 머티리얼 품질 상한입니다. 머티리얼 define `MATERIAL_QUALITY` 는 에셋 품질과 이 값 중 낮은 쪽이다(`MaterialPermutation::appendQualityDefines`).
         * @details 언리얼 장치 프로필 · 스케일러빌리티의 `r.MaterialQualityLevel` 자리다. 플랫폼 층(Android = Medium)과 품질 단계(low · medium)가 낮춘다.
         *          렌더러가 기동 때와 단계를 바꿀 때 머티리얼 캐시에 넣는다(`MaterialCache::setQualityCap`). 쿠커는 에셋 품질 아래 단계를 모두 굽는다(`ShaderCookRequestCollector`).
         */
        PROPERTY( Required )
        MaterialQualityLevel _materialQualityLevel{};

        /**
         * @brief 렌더 파이프라인 계열입니다. 기본 파일(`_defaultRenderPipeline`)과 기능 변형(깊이 프리패스 · DBuffer 데칼)을 담는다. 플랫폼 층(Config/Platform)과 품질 단계(RenderQuality.json)가 목록째 덮는다.
         * @details 그리는 파일은 기본 파일, 그다음 목록 차례로 팩이 요구한 기능(`PackEngineSettings::_listRequiredRenderFeature`)을 모두 받는 첫 파일이고, 없으면 기동 오류다(`RenderPipelineRequest::choose`).
         *          유니티 Quality 단계마다의 Render Pipeline Asset 과 그 Renderer 목록 자리다. 목록째 덮으므로 플랫폼 층이 다른 계열의 변형을 물려받지 않는다.
         *          `-gv_renderPipeline` 이 이 목록보다 앞서고 `-gv_forwardShading` 은 계열에서 포워드 파일만 본다. 품질 단계가 바뀌어 고른 결과가 달라지면 렌더러가 다시 고른다(`FrameRendererSubsystem`).
         */
        PROPERTY( Required )
        vector<DataPath> _listRenderPipeline;

        /**
         * @brief 요구 기능이 없을 때 그리는 파일입니다. `_listRenderPipeline` 안의 하나여야 한다(아니면 엔진 설정 읽기 오류 `RenderSettings.DefaultPipelineNotInFamily`).
         * @details 목록 차례로 기본을 정하면 JSON 에 역할이 보이지 않는다. 유니티 URP Asset 의 Default Renderer 칸 자리다. 계열을 덮는 층은 이 칸도 함께 적는다.
         */
        PROPERTY( Required )
        DataPath _defaultRenderPipeline;

        /**
         * @brief 셰이더 LOD 상한입니다. 머티리얼 define `SHADER_LOD` 는 에셋 값(`_permutations shaderLOD`)과 이 값 중 낮은 쪽이다(`MaterialPermutation::appendShaderLODDefine`).
         * @details 유니티 `Shader.globalMaximumLOD` 자리다. 플랫폼 층 · 품질 단계가 낮출 수 있고, 머티리얼 품질 상한과 함께 캐시에 넣는다(`MaterialCache::setQualityCap`).
         *          쿠커는 커밋된 설정 층(바탕 · 단계 표 · 플랫폼)에 적힌 값마다 굽는다(`ShaderCookRequestCollector`).
         */
        PROPERTY( Required )
        uint32 _maxShaderLOD{ 0 };

        /** @brief 프로브 GI 의 빛샘 막기 계수입니다(바이어스 · 뒷면 가중 · 체비쇼프 지수 — `ProbeVisibilitySettings`). */
        PROPERTY()
        ProbeVisibilitySettings _probeVisibility{};

        /**
         * @brief 반사 프로브 베이크가 거르는 원본(단계 0)의 밉 수 상한입니다(`ReflectionProbeAsset::makeFromFaces`, `SkyLightSettings::_filterMipCount` 와 같은 뜻).
         * @details 표본 수는 프로브마다의 칸(`ReflectionProbeComponent` Samples Per Texel)이다. 베이크는 에디터에서 한 번이라 스카이 라이트와 따로 둔다(언리얼도 캡처 설정이 따로다).
         */
        PROPERTY( Min = 1, Max = 11 )
        uint32 _reflectionProbeFilterMipCount{};

        /**
         * @brief 면광원(`RectLightComponent`)이 그림자를 드리우는지입니다. 아직 그림자 경로가 없어 켜면 오류를 한 번 남기고 그림자 없이 그린다.
         * @details 언리얼 Rect Light 는 점광처럼 큐브 그림자에 원천 크기의 반그림자를 얹는다. 들일 때 점광 · 스폿 아틀라스(`FrameShadowData::populateLocalShadows`)에 칸을 받는 자리다.
         */
        PROPERTY( Required )
        bool _bRectLightShadows{};

        /**
         * @brief 전용 렌더 스레드를 띄우는지입니다(거짓이면 게임 스레드가 바로 제출한다). `-gv_useRenderThread=0|1` 이 이 값보다 앞선다(`RenderThread::attach`).
         * @details 엔진 바탕은 참이고 웹 층(Config/Platform/Web)이 끈다. 언리얼 플랫폼 ini 의 `r.RHIThread.Enable` 자리다.
         *          장치가 받지 않으면(`RHICapabilities::_bDedicatedRenderThread`) 켜도 기동 오류다.
         */
        PROPERTY( Required )
        bool _bRenderThread{};

        /** @brief HZB 가림 판정이 켜졌을 때의 모양입니다(2 단계 · 문턱 — `OcclusionCullingSettings`). 렌더러가 기동 때 한 번 받아 사본을 쥔다. */
        PROPERTY()
        OcclusionCullingSettings _occlusionCulling{};

        /** @brief 자동 렌더 배율 조정기의 예산 · 단계 · 연속 횟수입니다(`gv_autoRenderScale` 이 켜질 때 게임 스레드가 읽는다 — `DynamicResolutionSettings`). */
        PROPERTY()
        DynamicResolutionSettings _autoRenderScale{};

        /**
         * @brief 계열을 보는 차례입니다 — 기본 파일, 그다음 목록 차례. 런타임 고르기(`RenderPipelineRequest::choose`)와 쿠킹 대조(`IShaderCookProvider::tryGetMissingRenderFeatures`)가 이 차례 하나를 쓴다.
         * @return 이 설정의 경로를 가리킵니다(설정을 다시 읽으면 낡는다).
         */
        [[nodiscard]] vector<string_view> makePipelineOrder() const
        {
            vector<string_view> listPath{ string_view( _defaultRenderPipeline.get() ) };
            for ( const DataPath& path : _listRenderPipeline )
            {
                if ( path != listPath.front() )
                    listPath.push_back( path.get() );
            }
            return listPath;
        }

        /**
         * @brief 칸 사이 규칙을 봅니다(`EngineConfig::validate` 가 부른다). 기본 파이프라인이 계열 안에 있는지, 짝을 이루는 하한 · 상한의 순서.
         * @details TAA 기록 비율 · 자동 노출 값은 쿠킹 define 으로 셰이더에 그대로 가서(`ShaderCompiler::appendEngineDefines`) 런타임에는 아무도 다시 보지 않는다.
         */
        void validate( ValidationContext& context ) const
        {
            _autoRenderScale.validate( context );
            if ( _taaHistoryWeight < _taaMinHistoryWeight )
                context.addError( "RenderSettings.TAAMinHistoryAboveMax", "_render._taaMinHistoryWeight %# is above _taaHistoryWeight %#", _taaMinHistoryWeight, _taaHistoryWeight );
            if ( _autoExposureHighPercent <= _autoExposureLowPercent )
                context.addError( "RenderSettings.AutoExposurePercentOrder", "_render._autoExposureHighPercent %# must be above _autoExposureLowPercent %#", _autoExposureHighPercent, _autoExposureLowPercent );
            if ( _autoExposureHistogramLogMax <= _autoExposureHistogramLogMin )
                context.addError( "RenderSettings.AutoExposureHistogramOrder", "_render auto exposure histogram log max %# must be above min %#", _autoExposureHistogramLogMax, _autoExposureHistogramLogMin );
            const string_view defaultPath = _defaultRenderPipeline.isSet() ? string_view( _defaultRenderPipeline.get() ) : string_view{};
            for ( const DataPath& path : _listRenderPipeline )
            {
                if ( defaultPath.empty() == false && path == defaultPath )
                    return;
            }
            context.addError( "RenderSettings.DefaultPipelineNotInFamily", "_render._defaultRenderPipeline '%#' is not in _render._listRenderPipeline", defaultPath );
        }

        /**
         * @brief 이 층이 기능 @p feature 를 일부러 끄면(스케일러빌리티) true 입니다. 쿠킹 대조(`IShaderCookProvider::tryGetMissingRenderFeatures`)와 런타임 패스 고르기(`RenderFrameSettings::capture`)가 이 함수 하나를 본다.
         * @details 볼륨 구름은 `SkyCloudSettings::_bVolumetric`, 볼륨 안개는 `VolumetricFogSettings::_bVolumetric`, 피사계 심도 · 모션 블러는 `_bDepthOfField` · `_bMotionBlur` 가 끈다.
         *          끄는 칸이 없는 기능(DBuffer 데칼 · 깊이 프리패스 · 화면 효과)은 false 다.
         */
        bool isFeatureScaledOff( RenderPipelineFeature feature ) const
        {
            const bool* pEnabled = findFeatureEnabledFlag( feature );
            return pEnabled != nullptr && *pEnabled == false;
        }

        /** @brief 이 층에서 기능 @p feature 를 켜고 끄는 칸입니다(`isFeatureScaledOff` 가 읽는 칸). 층에 칸이 없는 기능이면 nullptr 입니다. */
        const bool* findFeatureEnabledFlag( RenderPipelineFeature feature ) const
        {
            switch ( feature )
            {
                case RenderPipelineFeature::VolumetricClouds:
                    return &_skyClouds._bVolumetric;
                case RenderPipelineFeature::VolumetricFog:
                    return &_volumetricFog._bVolumetric;
                case RenderPipelineFeature::DepthOfField:
                    return &_bDepthOfField;
                case RenderPipelineFeature::MotionBlur:
                    return &_bMotionBlur;
                // 끄는 칸이 있는 기능만 적는다. DBuffer 데칼은 프로젝트 단위 요구라(언리얼 r.DBuffer 는 프로젝트 설정) 모바일도 프리패스 판으로 그리고,
                // 화면 효과는 파이프라인 파일이 뺐다고 적는다(`RenderPipelineDesc::_listUnsupportedFeature`).
                default:
                    return nullptr;
            }
        }
    };

    /**
     * @enum RHIDiagnosticSwitch
     * @brief 장치를 만들 때 켜는 GPU 진단(검증 층 · DRED · GPU 브레드크럼)의 기본값입니다. 진단마다 시작 인자(`-rhi-validation` · `-rhi-dred` · `-rhi-breadcrumbs`, `=0` 은 끔)가 이긴다(`RHIDiagnosticSwitches::resolveSwitch`).
     * @details 진단은 장치를 만들기 전에만 걸 수 있어 시작할 때 한 번 정한다 — 실행 중에 바꾸는 개발 변수가 아니다. 언리얼 Development 빌드의 `-d3ddebug` · `-gpucrashdebugging` 과 같다.
     *          게임은 Release 에서만 지어지므로 게임 결함은 Release 에서 인자로 켜서 본다.
     */
    ENUM()
    enum class RHIDiagnosticSwitch : uint8
    {
        None            = 0, ///< 파일에 값이 없다 — 장치 생성이 오류로 멈춘다(짐작하지 않는다)
        Off             = 1, ///< 끈다
        On              = 2, ///< 모든 구성에서 켠다(그 진단이 없는 구성은 듣지 않는다 — 검증 층은 배포 구성에 없다)
        DebugBuildOnly  = 3, ///< Debug 구성만 켠다
        NonShippingOnly = 4, ///< 배포가 아닌 구성(Debug · Release)만 켠다
    };

    /**
     * @enum RHIBackBufferFormat
     * @brief 요청할 수 있는 백버퍼 포맷입니다(EngineConfig `_rhi._backBufferFormat`). 언리얼 `r.DefaultBackBufferPixelFormat` 과 같은 자리입니다.
     * @details `RHIFormat` 전체가 아니라 백버퍼로 쓸 수 있는 둘만 담는다 — 깊이 · 압축 포맷을 요청하는 모양을 만들 수 없게 한다.
     *          백엔드가 실제로 채택한 값은 `IRHIDevice::getBackBufferFormat()` 이 답한다. 장치를 만들 때 한 번 읽는 기동 값이다.
     */
    ENUM()
    enum class RHIBackBufferFormat : uint8
    {
        RGBA8, ///< R8G8B8A8_UNORM — 계약 기본값(`constant::render::kBackBufferFormat`)
        BGRA8, ///< B8G8R8A8_UNORM — 백버퍼를 타깃으로 하는 PSO 가 이 포맷으로도 만들어지는지 돌려 보는 스위치
    };

    /**
     * @struct RHISettings
     * @brief 렌더 장치(`IRHIDevice::initialize`)가 읽는 정책 값입니다. 장치는 `RHISwapChainDesc` 로 받는다.
     * @details 값은 모두 `Config/Engine/EngineConfig.json` 의 `_rhi` 에 있다 — 빠진 숫자 키는 범위 검사(`Min`)에서 로드 오류다.
     *          검증 스위치(검증 층 · GBV · syncval)는 Engine 의 장치가 읽어야 해서 DevTools 만 읽는 `Config/Dev` 가 아니라 여기 둔다. 배포가 아닌 구성에서만 뜻이 있다.
     */
    REFLECT()
    struct SW_API RHISettings
    {
        REFLECT_BODY();

        /**
         * @brief 다른 스레드 · 프레임 밖 버퍼 업로드가 쓰는 스테이징 블록 하나의 크기(MB)입니다(Vulkan 업로드 커맨드버퍼 — 블록을 나눠 쓰고 프레임 펜스 뒤에 돌려받는다).
         * @details 한 업로드가 블록보다 크면 그 업로드만 전용 스테이징을 쓴다. Vulkan 만 읽는다(DX12 버퍼 갱신은 설정 없이 커지는 스테이징 슬롯 `RHIStagingPlacement` 를 쓴다).
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _uploadStagingMegabytes{};

        /** @brief 업로드 스테이징 블록이 이만큼 프레임 동안 쓰이지 않으면 놓습니다(블록 하나는 늘 남긴다). 업로드가 몰린 뒤의 상주 메모리를 돌려준다. */
        PROPERTY( Min = 1 )
        uint32 _uploadStagingIdleFrames{};

        /** @brief 파이프라인 캐시(Vulkan `VkPipelineCache` · D3D12 `ID3D12PipelineLibrary` · OpenGL 프로그램 바이너리)를 디스크에 저장하는 주기(초)입니다. 종료 전에 죽어도 그 주기 앞까지의 컴파일이 남는다. */
        PROPERTY( Min = 1, Units = s )
        Duration _pipelineCacheSaveInterval{};

        /**
         * @brief GPU 대기 하나(펜스 · 이벤트 쿼리 · 퓨처)의 제한 시간(초)입니다. 넘기면 GPU 가 멈춘 것으로 보고 장치 소실 경로로 넘긴다(`IRHIDevice::waitForGPU`).
         * @details Windows TDR 기본값(2 초)보다 넉넉히 둔다. 소프트웨어 래스터라이저(WARP · lavapipe)의 무거운 프레임도 넘지 않는 길이다.
         */
        PROPERTY( Min = 1, Units = s )
        Duration _gpuWaitTimeout{};

        /**
         * @brief 프레임당 업로드 바이트 예산(MB)입니다. 텍스처 전송과 버퍼 갱신이 같은 예산을 센다(`IRHIDevice::UploadBudget`). 유니티 `asyncUploadTimeSlice` 자리를 바이트로 잰다.
         * @details 버퍼 갱신은 그 프레임이 그릴 내용이라 세기만 하고, 비동기 텍스처 로드 · 밉 스트리밍이 예산을 다 쓴 프레임에서 나머지를 다음 프레임으로 미룬다. 넘친 몫은 다음 프레임 몫에서 뺀다.
         *          32 는 측정값이 아니라 60 fps 에서 약 2 GB/s(PCIe 3.0 x16 실효의 몇 분의 일)로, 4096² BC7 밉 체인 한 장(약 21 MiB)이 한 프레임에 드는 추정이다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _uploadMegabytesPerFrame{};

        /**
         * @brief 요청 백버퍼 포맷입니다(`RHIBackBufferFormat`, 언리얼 `r.DefaultBackBufferPixelFormat`). 백엔드가 실제로 채택한 값은 `IRHIDevice::getBackBufferFormat()` 이다.
         * @details DX 는 요청대로, Vulkan 은 서피스와 협상, GL 은 창 픽셀 포맷이라 늘 기본이다. 백버퍼를 타깃으로 하는 PSO 는 채택값으로 만든다.
         */
        PROPERTY( Required )
        RHIBackBufferFormat _backBufferFormat{};

        /**
         * @brief 소프트웨어 어댑터(WARP · CPU Vulkan)로 띄웁니다 — GPU 없는 CI 러너와 같은 래스터라이저를 이 PC 에서 고른다. 환경 변수 `SW_RHI_SOFTWARE_ADAPTER=1` 도 켠다.
         * @details 배포본에도 듣는다 — GPU 없는 기계에서 띄우는 길이다(언리얼 `-warp` 도 모든 구성에서 받는다). 언제 켤지는 엔진이, 어떻게 고를지는 백엔드가 정한다.
         */
        PROPERTY( Required )
        bool _bSoftwareAdapter{};

        /**
         * @brief 하드웨어 어댑터를 저전력 순서(하이브리드 노트북의 내장 GPU)로 고릅니다. 끄면 고성능 순서(OS 의 GPU 선호 · Vulkan 장치 종류)다 — 언리얼 `-preferIntel` 자리.
         * @details DX11 · DX12 · Vulkan 만 듣는다. GL 은 어댑터를 고르는 API 가 없어 실행 파일 내보내기(NvOptimusEnablement · AmdPowerXpress…)를 따른다.
         */
        PROPERTY( Required )
        bool _bPreferMinimumPower{};

        /**
         * @brief 텍스처 전송이 GPU 복사를 기다리는 동안 쥐는 업로드 스테이징 바이트의 상한(MB)입니다. 다섯 백엔드가 같은 뜻으로 읽는다.
         *        DX12 · Vulkan · GL 은 이 크기의 링으로, DX11 은 업로드마다 만드는 스테이징 텍스처의 합(`RHIStagingBudget`)으로 지킨다. 이보다 큰 한 장은 복사 중인 것이 없을 때 혼자 들어간다(`_stagingSingleMaxMegabytes` 까지).
         * @details 64 는 측정값이 아니라 4096² BC7 밉 체인(약 21 MiB) 몇 장을 동시에 담는 추정이다(측정 뒤 조정한다).
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _stagingRingMegabytes{};

        /**
         * @brief 텍스처 되읽기 링 용량(MB)입니다(GL · Vulkan). 이보다 큰 읽기 하나는 링이 빌 때 혼자 들어간다.
         * @details 64 는 측정값이 아니라 4K RGBA16F 렌더 타깃 한 장(약 63.3 MiB)을 담는 추정이다.
         */
        PROPERTY( Min = 1, Meta = "Units=MB" )
        uint32 _readbackRingMegabytes{};

        /**
         * @brief 링(`_stagingRingMegabytes`)보다 큰 업로드 · 텍스처 읽기 한 장을 혼자 받는 상한(MB)입니다(링 백엔드는 일회성 버퍼, DX11 은 예산 전부). 넘으면 `Rejected`, 0 이면 링보다 큰 한 장은 모두 `Rejected` 다.
         * @details 512 는 측정값이 아니라 8192² RGBA8 그림자 스냅샷(256 MiB)과 8K RGBA16F 뷰(약 253 MiB)를 받고 그 두 배에서 멈추는 추정이다. 한도가 없으면 잘못된 요청 하나가 그 크기의 버퍼를 만든다.
         */
        PROPERTY( Required, Meta = "Units=MB" )
        uint32 _stagingSingleMaxMegabytes{};

        /**
         * @brief 이 크기(KB) 이하의 텍스처 업로드는 스테이징 없이 바로 올립니다(지금은 DX11 `UpdateSubresource` 만). 0 이면 모두 스테이징이다.
         * @details 256 은 추정이다 — 잠금 안의 복사가 수십 µs 라 프레임에 비해 작고, 스테이징 한 장의 생성 · 추가 복사의 고정 비용과 비슷한 자리다(측정 뒤 조정한다).
         */
        PROPERTY( Required, Meta = "Units=KB" )
        uint32 _directUploadMaxKilobytes{};

        /**
         * @brief 그래픽 API 검증 층(D3D12 · D3D11 디버그 레이어, Vulkan 검증 레이어)을 켤지의 기본값입니다. 시작 인자 `-rhi-validation` 이 이긴다.
         * @details 검증 층은 배포가 아닌 구성(`SW_DO_CHECKS`)에만 컴파일돼 있다. 배포 구성은 이 값을 듣지 않는다.
         */
        PROPERTY()
        RHIDiagnosticSwitch _validationLayer{ RHIDiagnosticSwitch::None };

        /**
         * @brief D3D12 DRED(Device Removed Extended Data — 자동 브레드크럼 · 페이지 폴트)를 켤지의 기본값입니다. 시작 인자 `-rhi-dred` 가 이긴다.
         * @details DRED 는 런타임 기능이라 배포 구성에서도 인자로 켤 수 있다(플레이어 기계의 장치 소실을 좇을 때, 언리얼 `-gpucrashdebugging`). 패스 표지(`_gpuBreadcrumbs`)와는 따로다.
         */
        PROPERTY()
        RHIDiagnosticSwitch _dred{ RHIDiagnosticSwitch::None };

        /**
         * @brief GPU 브레드크럼(패스마다 GPU 표지 · Vulkan 체크포인트 — 장치 소실 뒤 마지막 패스 이름)을 켤지의 기본값입니다. 시작 인자 `-rhi-breadcrumbs` 가 이긴다.
         * @details 표지 한 번이 패스당 GPU 쓰기 하나라 값싸다. 배포 구성에서도 인자로 켤 수 있다(언리얼 `-gpucrashdebugging`). DRED(`_dred`)와는 따로다.
         */
        PROPERTY()
        RHIDiagnosticSwitch _gpuBreadcrumbs{ RHIDiagnosticSwitch::None };

        /** @brief GPU 기반 검증(D3D12 `SetEnableGPUBasedValidation` · Vulkan `VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT`)을 켭니다. 디버그 레이어가 켜진 실행에서만 듣는다. */
        PROPERTY()
        bool _bGPUBasedValidation{};

        /** @brief Vulkan 동기화 검증(`VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT`)을 켭니다. 검증 레이어가 켜진 실행에서만 듣는다. */
        PROPERTY()
        bool _bSynchronizationValidation{};
    };

    /**
     * @enum RHIDeviceLostPolicy
     * @brief 렌더 장치를 잃었을 때(TDR · 드라이버 재시작 · 개발 명령 `rhi.removeDevice`) 엔진이 할 일입니다. `EngineRenderer` 가 프레임마다 `IRHIDevice::isDeviceLost` 를 보고 고른다.
     * @details 언리얼은 `GetDeviceRemovedReason` → DRED 덤프 → 크래시 리포트 뒤 종료하고 Godot 4 도 치명 오류로 끝낸다(기본값 `Quit`).
     *          유니티는 D3D11 장치를 잃으면 장치를 다시 만들고 자원을 다시 올린다 — 그 자리가 `Recreate` 다. 다시 만드는 길은 백엔드 교체와 같은 하나
     *          (모듈 내리기 → `RHI::recreateDevice` → 자원 다시 올리기 → 모듈 세우기, `GameHostLoop::applyPendingDeviceChange` — 개발 · 배포 공통)이고,
     *          다시 만들기가 어려운 백엔드(`RHI::canRecreateAfterDeviceLost` — OpenGL 은 컨텍스트 · 창 픽셀 포맷, WebGPU 는 브라우저 장치)는 `Quit` 로 답한다.
     */
    ENUM()
    enum class RHIDeviceLostPolicy : uint8
    {
        None     = 0, ///< 파일에 값이 없다 — 기동이 오류로 멈춘다(정책을 짐작하지 않는다)
        Quit     = 1, ///< 손실을 처음 본 백엔드가 브레드크럼을 보고한 뒤, 그 프레임에 `ProcessExitCode::DeviceLost` 로 끝낸다
        Recreate = 2, ///< 같은 백엔드로 장치를 다시 만든다(프레임 끝의 재생성 길). 백엔드가 다시 만들 수 없으면 `Quit` 와 같고, 다시 만들기가 실패해도 `DeviceLost` 로 끝낸다
    };

    /**
     * @brief 패치 목록 서명을 요구하는지입니다(`EngineConfig::_patchSignaturePolicy`). 빈 키 칸으로 "서명 없음" 을 뜻하면 키를 빠뜨린 배포가 조용히 서명 확인을 끈다.
     * @details 스팀처럼 스토어가 무결성을 맡는 채널은 `Unsigned`, 직접 배포 · 핫픽스 채널은 `Signed` 다(언리얼 pak 서명은 프로젝트 설정의 켬 칸과 키가 따로다).
     */
    ENUM()
    enum class PatchSignaturePolicy : uint8
    {
        None     = 0, ///< 파일에 값이 없다 — 엔진 설정 읽기 오류다
        Unsigned = 1, ///< 서명을 보지 않는다. 키 칸은 비어 있어야 한다
        Signed   = 2, ///< 마운트 전에 패치 목록 서명을 확인한다. 키 칸 둘이 모두 64 자리 16 진이어야 한다
    };

    /**
     * @struct AssetSearchSettings
     * @brief 에셋을 찾는 도메인의 순서입니다. 설정 표가 서기 전에 구운 사본에서 이 섹션만 읽으므로(`BakedEngineConfig`) 내장 형식 칸만 둔다.
     */
    REFLECT()
    struct SW_API AssetSearchSettings
    {
        REFLECT_BODY();

        PROPERTY( Required )
        vector<string> _listAssetSearchPriority; ///< 에셋 검색 우선순위(앞이 먼저)
    };

    /**
     * @struct EngineConfig
     * @brief `Config/Engine/EngineConfig.json` 이 담는 엔진 기동 설정입니다.
     * @details 이 헤더는 형식(타입 · 범위)만 정하고 값은 모두 그 파일에 있습니다(언리얼 `BaseEngine.ini` 와 같은 바탕 층). 그래서 파일은 모든 키를 적고
     *          (`ConfigFileSchemaTest` 가 빠진 키를 막는다), 빠진 숫자 키는 범위 검사(`Min`)에서 로드 오류가 됩니다. 기동은 파일을 읽은 뒤에만 이 값을 봅니다
     *          (소유자는 `ConfigSubsystem` 이고 읽는 쪽은 `engine::EngineScopeUtil::getSubsystem<EngineConfig>()` 다 - 정적 활성본이 없어 표마다 값이 따로 있고, 다시 읽기는 제자리다).
     *          파일을 읽기 전에 필요한 에셋 검색 우선순위는 구성 때 베이크한 같은 파일의 사본을 `ContentRootSubsystem` 이 읽어 `AssetPaths::initialize` 에 넘깁니다.
     *          `ConfigBaseLayer` 메타는 프로젝트 설정 창이 이 파일을 "다른 값만" 이 아니라 모든 키로 쓰게 합니다(`ProjectSettingsDocument`).
     */
    REFLECT( Meta = "ConfigBaseLayer" )
    struct SW_API EngineConfig
    {
        REFLECT_BODY();

        PROPERTY()
        WindowSettings _window; ///< 창·백엔드 설정

        /** @brief 한 프레임이 인정하는 최대 가변 델타(초)입니다. 디버거 정지 같은 긴 멈춤을 잘라 냅니다. */
        PROPERTY( Min = 0.001, Units = s )
        float32 _maxFrameDeltaTime{};

        /**
         * @brief 고정 주기 한 스텝의 길이(초)입니다. 기본은 60Hz 입니다.
         * @details 고정 스텝 값의 출처는 이것 하나다 — 게임 `fixedUpdate` 와 씬 물리가 같이 쓴다(물리는 `PhysicsSettings::_subStepCount` 로 이 스텝을 나눈다,
         *          유니티 `Time.fixedDeltaTime` 과 같다).
         */
        PROPERTY( Min = 0.001, Units = s )
        float32 _fixedDeltaTime{};

        /**
         * @brief 게임 걸음 하나가 돌릴 수 있는 고정 스텝 수의 상한입니다(1 배속은 걸음 하나가 프레임 하나).
         * @details 상한을 넘긴 남은 시간은 버립니다. 남기면 느린 프레임이 더 많은 스텝을 불러
         *          더 느려지는 악순환이 됩니다. FrameTimestep 이 이 값을 적용합니다.
         */
        PROPERTY( Min = 1 )
        uint32 _maxFixedStepPerFrame{};

        /**
         * @brief 배속이 벽시계 실행의 한 프레임에 돌릴 수 있는 게임 걸음 수의 상한입니다. 넘는 배속은 실제로 이 배수까지만 빨라집니다.
         * @details 걸음마다 게임 · 씬 시뮬레이션을 통째로 돌므로 상한이 없으면 무거운 장면에서 프레임이 끝없이 길어진다(언리얼 `MaxSubsteps` · 유니티 `maximumDeltaTime` 자리).
         *          고정 프레임 시간(자동화 · 리플레이)은 결과가 같아야 하므로 자르지 않습니다. 설정값 16 은 시계 최대 배속과 같고, 잘리면 App 이 한 번 로그를 남깁니다.
         */
        PROPERTY( Min = 1, Max = 1024 )
        uint32 _maxGameStepPerFrame{};

        PROPERTY()
        AssetSearchSettings _assetSearch; ///< 에셋 검색 순서(기동은 설정 표보다 먼저 구운 사본에서 읽는다)

        /**
         * @brief 기동 스플래시 이미지(압축 없는 32bpp `.dds`, 도메인을 포함한 에셋 경로)입니다.
         * @details 스플래시는 엔진 기본 에셋 표(`EngineDefaultAssets`)와 에셋 색인보다 먼저 떠서 GUID 로 적지 못한다 — 엔진 설정의 경로다. 에디터 도메인은 팩에 담기지 않으므로
         *          낱개 파일을 읽지 않는 실행(배포 · `-cooked-content`)은 스플래시를 띄우지 않는다(`SplashSubsystem`).
         */
        PROPERTY( Required )
        DataPath _splashImage;

        /** @brief 원본 클립을 리타깃 프로필로 구운 클립의 폴더입니다(`<폴더>/<프로필 이름>/<원본 클립 파일 이름>`). 가져오기가 쓰고 애니메이션 셋이 읽는다(`AnimationSet::makeRetargetedClipPath`). */
        PROPERTY( Required, WriteTarget )
        DataPath _retargetedClipFolder;

        /** @brief 데이터 상속(`_base`, `DataInheritance`) 사슬의 깊이 상한입니다. 넘으면 그 파일은 로드 오류입니다. */
        PROPERTY( Min = 1 )
        uint32 _dataInheritanceMaxDepth{};

        PROPERTY()
        PatchSignaturePolicy _patchSignaturePolicy{ PatchSignaturePolicy::None }; ///< 패치 목록 서명을 요구하는지(`None` 이면 엔진 설정 읽기 오류)

        /**
         * @brief 패치 목록 서명 확인용 공개 키(ES256 P-256)의 x 좌표입니다(64 자리 16 진). `_patchSignaturePolicy` 가 `Signed` 일 때만 적는다.
         * @details 공개 키는 비밀이 아니다. 개인 키는 이 파일에 두지 않고 패치를 만드는 쪽이 `-patch-sign-key <PEM 경로>` 로만 받는다(`PackPatchTrust::resolve`).
         */
        PROPERTY()
        string _patchTrustPublicKeyXHex{};

        /** @brief 패치 목록 서명 확인용 공개 키의 y 좌표입니다(64 자리 16 진). */
        PROPERTY()
        string _patchTrustPublicKeyYHex{};

        PROPERTY()
        TextureFormatSettings _textureFormats{}; ///< 대상별 텍스처 압축 형식 목록

        PROPERTY()
        AudioSettings _audio{}; ///< 오디오 출력 장치 다시 열기 간격 · 클립 캐시 예산 · 크로스페이드 · 가림 검사 수

        PROPERTY( Required )
        RigidBodyReactionSettings _rigidBodyReaction{}; ///< 강체 접촉 반응의 문턱 · 반복 억제 · 반복 소리 수 · 데칼 수

        PROPERTY( Required )
        TerrainSettings _terrain{}; ///< 지형 정책 값 — 프레임마다 다시 만드는 청크 메시 수

        PROPERTY( Required )
        SceneTransitionSettings _sceneTransition{}; ///< 씬 전환을 여러 프레임에 나누는 시간 상한

        /**
         * @brief 창이 배경(포커스 없음)일 때도 패드 입력을 게임에 넣을지입니다(감사 P-10).
         * @details XInput · evdev 는 창과 상관없이 읽혀, 끄지 않으면 다른 창을 쓰는 동안 패드가 게임을 움직인다. SDL `JOYSTICK_ALLOW_BACKGROUND_EVENTS`(기본 끔)와 같은 자리다.
         */
        PROPERTY()
        bool _bBackgroundGamepadInput{};
        PROPERTY()
        RHIDeviceLostPolicy _deviceLostPolicy{ RHIDeviceLostPolicy::None }; ///< 렌더 장치를 잃었을 때 할 일(`None` 이면 기동이 오류로 멈춘다)

        PROPERTY()
        SubtitleSettings _subtitles{}; ///< 자막 표시 규칙(줄 수 · 최소 표시 시간 · 읽기 속도 · 크기 배율)

        PROPERTY()
        SequencerSettings _sequencer{}; ///< 시퀀스 재생(컷씬) 정책 값 — 빨리감기 배율

        PROPERTY()
        CharacterMeshCacheSettings _characterMeshCache{}; ///< 캐릭터 외형의 메시 캐시 크기와 프레임당 시간(게임 모듈이 보는 조각)

        PROPERTY()
        MinigameSettings _minigame{}; ///< 미니게임 흐름의 정책 값 — 쌓기 깊이 한도(게임 모듈이 보는 조각)

        PROPERTY()
        FileServeSettings _fileServe{}; ///< 개발 전용 장치 전송(Fileserve)의 응답 한도 · 시한

        PROPERTY()
        RenderSettings _render{}; ///< 렌더러 정책 값(PSO 예산 · …)

        PROPERTY( Required )
        InputSettings _input{}; ///< 입력 판정의 시간 · 거리 문턱(더블클릭 · 홀드 · 끌기 · 반복)과 스틱 바인딩의 기본 데드존. 입력 맵 파일은 문턱을 적지 못한다

        PROPERTY()
        RHISettings _rhi{}; ///< 렌더 장치 정책 값(할당 수 여유 · 파이프라인 캐시 저장 주기 · 검증 스위치)

        PROPERTY()
        NetSendThrottleSettings _netSendThrottle{}; ///< 연결 송신 속도의 상한 · 하한 · AIMD 계수(게임 세션이 `applyTo` 로 옮긴다)

        PROPERTY()
        MemoryBudgetSettings _memoryBudget{}; ///< 메모리 태그 예산 표(배포본은 프로파일러가 없어 듣지 않는다)

        /**
         * @brief 셰이더로 보내는 시간(머티리얼 시간 · VAT 시계 · 시간 구동 컴퓨트)을 접는 주기(초)입니다(`Duration::wrap`).
         * @details 셰이더 칸이 float32 라 접지 않으면 긴 실행에서 시간이 끊긴다(감사 C-12). 주기마다 한 번 시간이 0 으로 돌아간다 — Godot `time_rollover_secs` 와 같은 값이다.
         */
        PROPERTY( Min = 1, Units = s )
        Duration _shaderTimeRollover{};

        /**
         * @brief 모듈 언로드 · 종료 앞에서 남은 태스크를 기다리는 한도(초)입니다(`GameHostLoop::flushRenderWorkers`).
         * @details 넘기면 남은 태스크 수와 이름 하나를 적고 프로세스를 멈춘다. 그대로 언로드하면 도는 태스크가 해제된 모듈 코드를 실행하고, 끝없이 기다리면 말없이 매달린다.
         */
        PROPERTY( Min = 1, Max = 3600, Units = s )
        Duration _moduleUnloadTaskWait{};

        /**
         * @brief 칸 사이 규칙이 있는 섹션을 검사합니다. 읽기 · 다시 읽기 · 층 합치기 뒤에 `ConfigReader::readConfigJSON` 이 부른다.
         * @details 칸 하나의 범위는 `PROPERTY( Min/Max )` 가 보고, 여기는 칸 사이 규칙과 이름 표 대조다. 틀리면 엔진 설정 읽기가 실패해 기동이 멈춘다.
         */
        void validate( ValidationContext& context ) const;

        SW_SUBSYSTEM_SLOT_WITH( EngineConfig, const EngineConfig, SubsystemSlot, Required, HostOnly );
    };
} // namespace sw
