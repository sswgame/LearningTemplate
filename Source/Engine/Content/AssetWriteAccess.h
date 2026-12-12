/**
 * @file AssetWriteAccess.h
 * @brief 에셋 id 를 푼 읽기 경로(`DiskPath`)를 쓰는 경로(`AbsolutePath`)로 여는 허가입니다. 아래 친구만 열 수 있다. 이 목록이 콘텐츠를 쓰는 문의 전부다.
 * @details 에디터 코드는 모두 `editor::AssetWriter` 를 지난다(읽기 전용 · 밖에서 바뀜 확인). 나머지는 에디터 아래 층이 스스로 쓰는 자리다: 활성 씬(에디터 명령이 확인한 뒤 부른다) ·
 *          골든 기록 · 머티리얼 그래프 생성물. 새 문을 더하기 전에 `AssetWriter` 로 쓸 수 있는지 먼저 본다.
 *          위 층 주인은 `KeyIssuer<AssetWriteAccess>` 를 물려받은 그 층의 접근 형식이 친구 목록을 든다(개발 도구 `DevToolsAssetWriteAccess`, 에디터 `EditorAssetWriteAccess`).
 *          이 헤더는 위 층 형식 이름을 모른다.
 */
#pragma once
#include "Core/Base/PassKey.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    class SceneSubsystem;

    /**
     * @class AssetWriteAccess
     * @brief 콘텐츠를 쓰는 허가 열쇠입니다(파일 머리말). 열쇠를 가진 쪽만 `toWritablePath` 를 부른다.
     */
    class AssetWriteAccess : public PassKey
    {
    public:
        /** @brief @p path 에 쓸 경로입니다. 같은 글이다(`AbsolutePath::openWritable` — 검증한 형식을 글로 다시 검사하지 않는다). */
        [[nodiscard]] AbsolutePath toWritablePath( const DiskPath& path ) const { return PathKeyIssuer::open( path ); }

    private:
        /** @brief Core 열쇠 `WritablePathKey` 를 이 문 안에서만 낸다(이 형식은 이미 `PassKey` 를 물려받아 `KeyIssuer` 를 함께 물려받지 않는다). */
        struct PathKeyIssuer : private KeyIssuer<WritablePathKey>
        {
            [[nodiscard]] static AbsolutePath open( const DiskPath& path ) { return AbsolutePath::openWritable( path, issueKey() ); }
        };

        friend class SceneSubsystem;              // 활성 씬 저장
        friend class KeyIssuer<AssetWriteAccess>; // 위 층의 접근 형식
        AssetWriteAccess() {}                     // NOLINT(modernize-use-equals-default) — `= default` 면 C++17 집합체라 `{}` 가 private 를 비켜 간다
    };
} // namespace sw
