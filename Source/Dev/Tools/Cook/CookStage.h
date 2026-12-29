/**
 * @file CookStage.h
 * @brief 콘텐츠 쿠킹(`App --cook-scenes` · `--cook-all`)의 단계(씬 · 프리팹 · 정점 애니메이션 · 내비메시 · 번역 표) 등록 줄과 그 목록입니다.
 * @details 단계 하나는 쿠커 하나다. 쿠커 .cpp 가 `SW_STATIC_REGISTRATION( cookStage, … )` 한 줄로 올리고, 부르기 · 시간 재기 · 결과 로그 · 실패 판정은 `runAll` 한 곳이 한다 —
 *          새 쿠커를 더할 때 고치는 기존 파일이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/CoreFwd.h"
#include "Core/Registry/NamedEntryRegistry.h"

namespace sw
{
    struct SceneEngineSubsystems;

    class CookCache;
    class ShippedRenderFeatureCheck;

    /** @brief 모든 단계가 함께 받는 값입니다. 쿠킹 세션 밖에서 한 번 구한다(세션 안에서는 작업 밖의 에셋 읽기가 실패한다). 참조는 쿠킹이 끝날 때까지 산다. */
    struct CookStageContext
    {
        const AbsolutePath&              _contentRoot;                      ///< 콘텐츠 루트(절대 경로). 쿠킹본의 상대 경로가 여기서 정해진다
        const AbsolutePath&              _cookedDir;                        ///< 산출물 스테이징 폴더(절대 경로)
        const CookCache&                 _cookCache;                        ///< 기록과 DDC. 출력마다 작업(`CookJob`) 하나이고, 기록이 새것이면 DDC 의 출력을 다시 쓴다
        const SceneEngineSubsystems&     _sceneServices;                    ///< 쿠킹용 씬을 지을 엔진 서비스 묶음. 런타임 씬과 같은 묶음이다
        const ShippedRenderFeatureCheck& _featureCheck;                     ///< 렌더 기능 대조의 자리와 범위(팩을 구우면 팩이 담는 원본만)
        uint64                           _reflectionDigest{ 0 };            ///< 리플렉션 지문(`CookReflectionDigest::compute`)
        optional<float32>                _vertexAnimationFramesPerSecond{}; ///< VAT 프레임율(군중 표). 비었으면 표를 읽지 못한 것이라 그 단계가 실패로 센다
    };

    /** @brief 단계 하나의 결과입니다. */
    struct CookStageResult
    {
        uint32 _writtenCount{ 0 }; ///< 쓴(다시 쓴 것 포함) 주 출력 수
        uint32 _failedCount{ 0 };  ///< 읽거나 굽거나 쓰지 못한 수. 하나라도 있으면 쿠킹이 실패다
    };

    /** @brief 쿠킹 단계 하나의 등록 줄입니다(파일 머리말). */
    struct CookStage
    {
        using RunFunction = CookStageResult ( * )( const CookStageContext& context );

        const utf8* _pName{ nullptr };            ///< 단계 이름(로그 · 테스트)
        int32       _order{ 0 };                  ///< 작을수록 먼저 돈다
        uint8       _bOutputRequired{ SW_FALSE }; ///< 쓴 것이 하나도 없으면 실패다(씬이 없는 배포본은 없다)
        RunFunction _pRun{ nullptr };

        static constexpr const utf8* kEntryType = "Cook stage";

        const utf8* getEntryName() const { return _pName; }
        int32       getEntryOrder() const { return _order; }
        bool        isEntryValid() const { return _pRun != nullptr; }
        /** @brief 등록 목록입니다((순서, 이름) 순). */
        static RegistrationList<const CookStage>& getEntries();

        /** @brief 올라온 단계를 차례로 모두 돌리고 단계마다 결과와 시간을 로그로 남깁니다. 하나라도 실패하면 false 입니다(남은 단계도 돌아 실패를 한 번에 알린다). */
        [[nodiscard]] static bool runAll( const CookStageContext& context );
    };

    /** @brief `SW_STATIC_REGISTRATION` 이 두는 쿠킹 단계의 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( CookStageAutoRegister, CookStage );
} // namespace sw
