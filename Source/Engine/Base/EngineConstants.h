/**
 * @file EngineConstants.h
 * @brief 엔진 기본 상수(뷰포트 크기 · 기본 언어)와 팩 · 폴더 이름, 여러 영역이 함께 쓰는 엔진 바닥의 작은 열거 · 별칭입니다. 에셋 경로는 EngineDefaultAssets(enginedefaultassets.xml)가 정합니다.
 * @details 열거 · 별칭은 언리얼 `EngineTypes.h` 의 자리다: 축 · 평면, 처리기, 재생 반복 · 방향, 글 방향, 애니메이션 알림 종류, 값 비교, 네트워크 오브젝트 번호.
 *          쓰는 층이 여럿이고 가장 낮은 쪽이 층 0 ~ 5(Behavior · Text · Input · Object)라 주인 모듈로 올리지 못한다. 리플렉션 열거라 Core 에도 둘 수 없다(Core 에는 ENUM() 이 없다).
 *          include 는 Core 상수 · 열거형 표식 · `<cmath>` 뿐이고 엔진 PCH(`EngineMinimal.h`)가 담는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <cmath>

namespace sw
{
    // 렌더 백엔드 계약 상수(`constant::render` — 프레임 수 · 형식 · 정렬)는 RHI 형식 값이 필요해 `RHIConstants.h` 에 있다. 분류 목록은 `Core/Base/Constants.h`.
    namespace constant::window
    {
        /** @brief 창을 띄우기 전 클라이언트 크기의 처음 값입니다(창 · 스왑체인 서술 · 화면 설정 요청 · 뷰포트). 실제 크기는 EngineConfig `_window` 가 정한다. */
        inline constexpr uint32 kDefaultClientWidth  = 1280;
        inline constexpr uint32 kDefaultClientHeight = 720;
        /** @brief 기본 뷰포트 크기입니다(클라이언트 크기와 같다). */
        inline constexpr float32 kDefaultViewportWidth  = static_cast<float32>( kDefaultClientWidth );
        inline constexpr float32 kDefaultViewportHeight = static_cast<float32>( kDefaultClientHeight );
    } // namespace constant::window

    namespace constant::physics
    {
        /** @brief 기본 중력 가속도의 크기(m/s²)입니다. 물리 세계 · 탄도 · 파괴 하중 · 코스터가 같은 값을 씁니다. */
        inline constexpr float32 kDefaultGravity = 9.81f;
    } // namespace constant::physics

    namespace constant::locale
    {
        /** @brief 기본 언어 코드입니다. */
        inline constexpr const utf8* kDefaultLanguage = "en_US";
    } // namespace constant::locale

    /**
     * @brief Resource 아래 팩 · 폴더 이름입니다.
     * @details XML 보다 먼저 콘텐츠 루트를 찾아야 하므로 컴파일 상수로 둡니다.
     *          파이프라인 · 셰이더 · InputMap 경로는 EngineDefaultAssets 가 정합니다.
     */
    namespace constant::path
    {
        // `inline static` 이 아니라 `inline` 이다. 네임스페이스 스코프에서 `static` 은 내부 연결을
        // 주므로 `inline` 이 하는 일이 없어지고, TU 마다 사본이 하나씩 생긴다. 위 `constant::*`
        // 블록도 `inline constexpr` 로 적는다. 한 파일에 두 철자를 두지 않는다.

        /** @brief 엔진 기본 제공 에셋 팩입니다. */
        inline constexpr const utf8* kEnginePack = "engine";
        /** @brief 게임 공용 에셋 팩입니다. */
        inline constexpr const utf8* kCommonPack = "common";
        /** @brief 활성 게임 에셋 팩입니다. */
        inline constexpr const utf8* kGamePack = "game";
        /** @brief 에디터 전용 에셋 팩입니다. */
        inline constexpr const utf8* kEditorPack = "editor";
        /**
         * @brief 게임 팩(`game/<팩>`) 앞에 오는 공용 팩입니다(낮은 우선순위가 앞). 쿠커 · 셰이더 include 루트 · 개발 명령이 이 목록 하나를 쓴다.
         * @details 개발 정책의 도메인 목록(`AssetReferenceFields` 의 `_listDomain`)에 모두 있어야 한다(`AssetReferenceFields::load` 가 본다). 배포 쿠커는 개발 정책 파일을 읽지 않아 컴파일 상수로 둔다.
         */
        inline constexpr const utf8* kArrSharedPack[] = { kEnginePack, kCommonPack };

        /** @brief 셰이더 폴더 이름입니다. */
        inline constexpr const utf8* kShaderFolder = "shaders";
        /** @brief 텍스처 폴더 이름입니다. */
        inline constexpr const utf8* kTextureFolder = "textures";
        /** @brief 씬(맵) 폴더 이름입니다. */
        inline constexpr const utf8* kMapsFolder = "maps";
        /** @brief 프리팹 폴더 이름입니다. */
        inline constexpr const utf8* kPrefabsFolder = "prefabs";
        /** @brief 데이터 테이블 폴더 이름입니다. */
        inline constexpr const utf8* kDataFolder = "data";
        /** @brief 현지화 폴더 이름입니다. */
        inline constexpr const utf8* kLocalizationFolder = "localization";
        /** @brief 프리셋 폴더 이름입니다. */
        inline constexpr const utf8* kPresetsFolder = "presets";
        /** @brief 전역 변수 저장 폴더 이름입니다. */
        inline constexpr const utf8* kGlobalVarsFolder = "globalvars";

        /** @brief 엔진 셸 기동 XML 입니다(Content 기준 상대 경로). */
        inline constexpr const utf8* kEngineDefaultAssets = "engine/data/enginedefaultassets.xml";
        /** @brief 팩 상대 게임 설정 파일입니다(`GameSettings`). 게임마다 이 이름 하나다. */
        inline constexpr const utf8* kGameSettingsFile = "data/gamesettings.xml";
        /** @brief 에셋 메타 파일 확장자입니다. */
    } // namespace constant::path

    // ------------------------------------------------------------------------------
    // 축 · 평면
    // ------------------------------------------------------------------------------
    /**
     * @brief 월드 좌표의 축 하나입니다. 리플렉션 열거(캐릭터 편집기 대칭 규칙 파일이 이름 `X` · `Y` · `Z` 로 적는다)입니다. 정렬 · 대칭 축이 같은 값을 쓴다.
     * @details 언리얼 `EAxis` 의 자리다. "없음" 이 있는 축(애니메이션 대칭 `AnimationMirrorAxis`)은 따로 둔다. 없음을 받지 않는 자리에 없음이 들어가지 않게 하려는 것이다.
     */
    ENUM()
    enum class CoordinateAxis : uint8
    {
        X = 0,
        Y,
        Z,
    };

    /** @brief 월드 자리를 내리는 평면입니다. 3D 는 XZ(위 = Y), 2D 는 XY(z = 0)입니다. 격자 · 경로 평면이 같은 값을 쓴다. */
    enum class WorldPlane : uint8
    {
        XZ = 0, ///< 3D 지면(y 가 높이). `NavGrid` 의 평면이다
        XY,     ///< 2D 화면(z = 0)
    };

    // ------------------------------------------------------------------------------
    // 처리기
    // ------------------------------------------------------------------------------
    /** @brief 일을 하는 처리기입니다. VFX 방출기의 시뮬레이션 자리(언리얼 Niagara 의 Sim Target)와 메시 인스턴스 배치의 값을 쓰는 쪽이 같은 값을 쓴다. 리플렉션 열거입니다. */
    ENUM()
    enum class ProcessorKind : uint8
    {
        CPU,
        GPU,
    };

    // ------------------------------------------------------------------------------
    // 재생 반복 · 방향
    // ------------------------------------------------------------------------------
    /**
     * @brief 재생이 끝에 닿았을 때 무엇을 할지입니다. 파일에는 열거자 이름으로 적힌다(`"Loop"`).
     * @details 재생하는 계통(시퀀서 · UI 애니메이션 · 시나리오 단계 등)이 같은 값을 쓴다. 값 집합은 Godot `Animation.LoopMode` · 유니티 `WrapMode` 를 따른다.
     */
    ENUM()
    enum class LoopMode : uint8
    {
        Once     = 0, /**< 끝에서 멈추고 재생을 끝냅니다. */
        Loop     = 1, /**< 끝을 지나면 반대쪽 끝에서 같은 방향으로 이어 갑니다. */
        PingPong = 2, /**< 끝에서 방향을 뒤집어 돌아옵니다(속도 값은 그대로, 방향 표지만 뒤집는다). */
    };

    /**
     * @brief 재생 방향입니다. 파일에는 열거자 이름으로 적힌다(`"Reverse"`).
     * @details 언리얼 `UUMGSequencePlayer` 의 Forward · Reverse 와 `ULevelSequencePlayer::PlayReverse` 자리다. 속도는 크기만 들고 방향은 이 값이 정한다.
     */
    ENUM()
    enum class PlayDirection : uint8
    {
        Forward = 0, /**< 처음에서 끝으로 갑니다. */
        Reverse = 1, /**< 끝에서 처음으로 갑니다. */
    };

    // ------------------------------------------------------------------------------
    // 글 방향
    // ------------------------------------------------------------------------------
    /**
     * @brief 글의 쓰기 방향입니다. 셰이핑 런 · 문단 방향(Text), 문화권(Localization), 위젯 흐름 방향(UI)이 같은 열거를 쓴다.
     * @details 언리얼 `ETextFlowDirection` · `EFlowDirection` 자리다. 위젯의 "부모를 따름" 은 열거에 넣지 않고 `optional<TextDirection>` 으로 둔다
     *          (셰이퍼 · 양방향 알고리즘에 풀리지 않은 값이 닿지 않는다).
     */
    ENUM()
    enum class TextDirection : uint8
    {
        LeftToRight,
        RightToLeft
    };

    // ------------------------------------------------------------------------------
    // 애니메이션 알림 종류
    // ------------------------------------------------------------------------------
    /**
     * @enum AnimationNotifyPhase
     * @brief 울린 알림의 종류입니다. 길이 없는 알림은 `Instant` 하나이고, 구간 알림은 `Begin` 과 `End` 가 따로 울립니다(언리얼의 AnimationNotify 와 AnimationNotifyState).
     * @details `Component.h`(PCH 안)의 `AnimationNotifyInfo` 가 값으로 든다. 컴포넌트 모델 코어(층 5)는 Animation 폴더를 include 하지 않으므로 여기 둔다.
     *          구간 사이의 매 프레임(`Tick`)은 트랙이 아니라 구간을 열어 둔 쪽(알림 디스패치)이 센다. 트랙은 지나간 시각만 안다.
     */
    enum class AnimationNotifyPhase : uint8
    {
        Instant = 0,
        Begin,
        End,
    };

    // ------------------------------------------------------------------------------
    // 값 비교
    // ------------------------------------------------------------------------------
    /**
     * @brief 두 값의 비교입니다. 리플렉션 열거(애니메이션 그래프 XML "op" · 머티리얼 · 파이프라인 XML 의 깊이 · 스텐실 비교가 이름으로 적는다)입니다.
     * @details 조건식 · 애니메이션 전이 · 행동 트리 블랙보드 조건과 GPU 깊이 · 스텐실 비교가 같은 열거를 쓴다. 유니티 `UnityEngine.Rendering.CompareFunction` 이 깊이 · 스텐실 ·
     *          셰이더 속성에 한 열거인 자리다. 열거자 순서는 Vulkan `VkCompareOp` · D3D `D3D12_COMPARISON_FUNC`(1 부터) 순서다. 백엔드 표는 `makeKeyedEnumTable` 이라
     *          순서가 틀려도 컴파일이 잡는다.
     */
    ENUM()
    enum class CompareOp : uint8
    {
        Never,
        Less,
        Equal,
        LessEqual,
        Greater,
        NotEqual,
        GreaterEqual,
        Always,
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /** @brief `CompareOp` 의 계산입니다. */
    struct CompareOpInfo
    {
        /**
         * @brief @p lhs @p op @p rhs 가 참인지 봅니다. `Never` 는 늘 거짓, `Always` 는 늘 참입니다(GPU 비교와 같다).
         *        그 밖에는 한쪽이 NaN(값 없음)이면 거짓입니다(있는지는 따로 묻는다).
         * @param equalTolerance 같다고 볼 거리입니다. 0 이면 정확히 같아야 합니다.
         */
        static bool evaluate( CompareOp op, float64 lhs, float64 rhs, float64 equalTolerance = 0.0 )
        {
            if ( op == CompareOp::Always )
                return true;
            if ( std::isnan( lhs ) || std::isnan( rhs ) )
                return false;
            const float64 distance = lhs > rhs ? lhs - rhs : rhs - lhs;
            const bool    bEqual   = lhs == rhs || distance < equalTolerance;
            switch ( op )
            {
                case CompareOp::Equal:
                    return bEqual;
                case CompareOp::NotEqual:
                    return bEqual == false;
                case CompareOp::Less:
                    return lhs < rhs;
                case CompareOp::LessEqual:
                    return lhs <= rhs;
                case CompareOp::Greater:
                    return lhs > rhs;
                case CompareOp::GreaterEqual:
                    return lhs >= rhs;
                case CompareOp::Never:
                case CompareOp::Always:
                case CompareOp::Count:
                    break;
            }
            return false;
        }
    };

    // ------------------------------------------------------------------------------
    // 네트워크 오브젝트 번호
    // ------------------------------------------------------------------------------
    /**
     * @brief 서버와 클라이언트가 같은 오브젝트를 부르는 번호입니다. 0 은 번호 없음, 맨 아래 비트가 켜지면 생성 번호, 꺼지면 씬 번호입니다(`NetObjectTableSubsystem` 이 매긴다).
     * @details 복제 키트(파괴 · 페어드 애니메이션)의 메시지 헤더가 번호표 전체(`NetObjectTableSubsystem.h`) 없이 형식만 쓴다.
     *          64 비트다. 씬 번호가 이름의 해시라 31 비트로는 이름이 다른 오브젝트 수천 개에서 겹칠 확률이 무시할 수 없었다(겹치면 둘 다 복제를 잃는다).
     *          와이어에는 가변 길이 정수(`BitWriter::writeVarUint`)로 싣는다. 생성 번호는 작아 1 ~ 3 바이트, 씬 번호는 9 바이트다(언리얼 NetGUID 도 64 비트).
     */
    using NetObjectID = uint64;
} // namespace sw
