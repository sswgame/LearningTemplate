/**
 * @file LipSyncImporter.h
 * @brief 음성(`voice/` 의 .wav · .ogg)을 분석해 비즘 트랙(음성 곁 `<…>/voice/<이름>.visemes.xml`)으로 임포트합니다. `App --import-models` 가 모델 · 아틀라스 다음에 모두 부르고,
 *        에디터 핫 리로드는 오디오 종류의 음성 원본 규칙이 단 길(`importChangedSources`)로 바뀐 음성만 다시 굽는다.
 * @details 원본 폴더 `voice/` 는 팩에 담기는 런타임 소리 폴더다(정체성 규칙 `_bPackedSource`). 트랙은 일반 임포트 결과라 스탬프 · 판 · 고아 거두기를 다른 임포터와 같은 틀
 *          (`AssetImportPipeline`)에서 받는다. 팩은 리치로 고르므로 담긴 음성에서 트랙으로 가는 고리는 곁 파일 규칙(`VisemeTrack::makePathForAudio`)이다.
 *          언리얼의 오디오 임포트 후처리(사운드 웨이브에서 립싱크 시퀀스를 굽는 플러그인)와 같은 자리다(기억에 의존한 비교).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/File/FileWritePolicy.h"

namespace sw
{
    class AssetPaths;
    struct AssetIdentityRules;
} // namespace sw

namespace sw::editor
{
    struct AssetImportSummary;
    struct AssetSourceBatch;

    /** @struct LipSyncImporter @brief 음성 → 비즘 트랙 임포트입니다. */
    struct LipSyncImporter
    {
        /**
         * @brief 콘텐츠 트리의 모든 `voice/` 를 스탬프와 대조하고, @p mode 가 Apply 이면 어긋난 것을 임포트합니다.
         * @details 분석 표(`EngineDefaultAssets::_lipSyncSettings`)는 부른 스레드에서 한 번 읽어 넘긴다. 표 · 음성 디코더(`IMonoAudioDecoder`)가 없으면 문제 한 줄로 멈춘다
         *          (오디오를 짓지 않는 서버 구성은 디코더가 없다).
         */
        [[nodiscard]] static AssetImportSummary importAllLipSync( const AssetPaths& assetPaths, WriteMode mode );

        /** @brief `voice/` 아래의 음성 원본(정체성 규칙의 원본 확장자)이면 true 입니다. 폴더 밖의 같은 확장자는 그냥 소리다. */
        [[nodiscard]] static bool isRawVoicePath( string_view path );
        /**
         * @brief 규칙 @p rules 의 음성 줄 원본 확장자가 공통 디코더가 읽는 소리 접미사(`AudioClipAssetType::isDecodable`)와 같은 집합이면 true 입니다.
         * @details 확장자의 정본은 소리 종류 표다. 런타임 트랙 찾기(`VisemeTrack::makePathForAudio`)는 개발 정책 파일을 읽지 못하고, 규칙 줄은 파이썬 도구와 팩 거르기가 읽어 지울 수 없다.
         *          그래서 규칙 줄은 정본과 대조만 하고, 어긋나면 두 임포트 길(`importAllLipSync` · `importChangedSources`)이 멈춘다.
         */
        [[nodiscard]] static bool hasDecodableVoiceExtensions( const AssetIdentityRules& rules );
        /** @brief 핫 리로드가 넘긴 파일 가운데 음성 원본의 트랙을 다시 굽습니다. 워커에서 불린다(`AssetSourceBatchImporterFunction`). */
        static void importChangedSources( AssetSourceBatch& batch );
    };
} // namespace sw::editor
