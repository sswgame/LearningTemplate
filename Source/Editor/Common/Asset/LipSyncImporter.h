/**
 * @file LipSyncImporter.h
 * @brief 음성(`voice/` 의 .wav · .ogg)을 분석해 비즘 트랙(`visemes/<이름>.visemes.xml`)으로 임포트합니다(`App --import-models` 가 모델 · 아틀라스 다음에 부른다).
 * @details 원본 폴더 `voice/` 는 팩에 담기는 런타임 소리 폴더다(정체성 규칙 `_bSourcePacked`). 트랙은 일반 임포트 결과라 스탬프 · 판 · 고아 거두기를 다른 임포터와 같은 틀
 *          (`AssetImportDigestUtil`)에서 받는다. 팩은 리치로 고르므로 담긴 음성에서 트랙으로 가는 고리는 곁 파일 규칙(`VisemeTrack::makePathForAudio`)이다.
 *          언리얼의 오디오 임포트 후처리(사운드 웨이브에서 립싱크 시퀀스를 굽는 플러그인)와 같은 자리다(기억에 의존한 비교).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    class AssetPaths;
} // namespace sw

namespace sw::editor
{
    enum class AssetImportMode : uint8;

    struct AssetImportSummary;

    /** @struct LipSyncImporter @brief 음성 → 비즘 트랙 임포트입니다. */
    struct LipSyncImporter
    {
        /**
         * @brief 콘텐츠 트리의 모든 `voice/` 를 스탬프와 대조하고, @p mode 가 ImportStale 이면 어긋난 것을 임포트합니다.
         * @details 분석 표(`EngineDefaultAssets::_lipSyncSettings`)는 부른 스레드에서 한 번 읽어 넘긴다. 표 · 음성 디코더(`IVoiceDecoder`)가 없으면 문제 한 줄로 멈춘다
         *          (오디오를 짓지 않는 서버 구성은 디코더가 없다).
         */
        [[nodiscard]] static AssetImportSummary importAllLipSync( const AssetPaths& assetPaths, AssetImportMode mode );
    };
} // namespace sw::editor
