/**
 * @file SystemFontLocator.h
 * @brief OS 시스템 폰트 폴더와 그 안의 폰트 파일을 찾습니다(런타임 텍스트와 에디터 ImGui 가 함께 씁니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    /**
     * @struct SystemFontCandidates
     * @brief 용도별 글꼴 파일 이름 후보의 정본 한 벌입니다(앞의 것부터 `SystemFontLocator` 가 찾는다. 에디터 ImGui 글꼴과 Wayland 스플래시 글이 함께 읽는다).
     * @details OS 가 싣는 파일 이름은 조절 값이 아니라 플랫폼 사실이라 코드 표다. 한 목록에 Windows · 리눅스 이름을 함께 두며 없는 OS 의 이름은 찾지 못해 건너뛴다.
     *          내보내지 않는 헤더 전용 형식이다(`SW_API` 클래스 안의 인라인 정적 배열은 DLL 경계에서 주소가 갈린다). 후보가 바뀌면 여기 한 곳만 고친다.
     *          글꼴 패밀리 단위 대체 사슬은 `font_catalog.xml` 의 몫이고 이 표와 다른 일이다(패밀리 → 플랫폼별 파일).
     */
    struct SystemFontCandidates
    {
        /** @brief 라틴 본문(산세리프) 후보입니다. */
        static constexpr string_view kBase[] = { "segoeui.ttf", "NotoSans-Regular.ttf", "DejaVuSans.ttf", "LiberationSans-Regular.ttf", "Ubuntu-R.ttf", "FreeSans.ttf" };
        /** @brief 고정폭 후보입니다(에디터 로그 · 콘솔 줄). */
        static constexpr string_view kMono[] = { "consola.ttf", "Consolas.ttf", "DejaVuSansMono.ttf", "LiberationMono-Regular.ttf", "NotoSansMono-Regular.ttf", "UbuntuMono-R.ttf", "FreeMono.ttf" };
        /** @brief 한글 후보입니다(라틴 글꼴에 없는 글자를 채운다). */
        static constexpr string_view kKorean[] = { "malgun.ttf",
                                                   "malgunsl.ttf",
                                                   "NanumGothic.ttf",
                                                   "NanumBarunGothic.ttf",
                                                   "NotoSansCJK-Regular.ttc",
                                                   "NotoSansCJKkr-Regular.otf",
                                                   "NotoSansKR-Regular.otf",
                                                   "DroidSansFallbackFull.ttf" };
        /** @brief 한글 글꼴에 없는 가나 · 한자 후보입니다(한글 다음에 병합). */
        static constexpr string_view kJapanese[] = { "YuGothR.ttc", "meiryo.ttc", "msgothic.ttc", "NotoSansCJK-Regular.ttc", "NotoSansCJKjp-Regular.otf", "NotoSansJP-Regular.otf", "DroidSansFallbackFull.ttf" };
    };

    /**
     * @class SystemFontLocator
     * @brief 시스템 폰트 폴더 목록과 파일 이름으로 찾기를 제공합니다. 찾는 쪽(글꼴 서비스 · Wayland 글 그리기)이 값으로 들고, 리눅스의 하위 폴더 색인은 그 값이 갖는다.
     * @details 찾는 쪽마다 하나라 색인을 두 번 훑을 수 있지만, 훑기는 쓰는 쪽마다 처음 한 번이다
     *          (Godot `OS::get_system_font_path` 가 상태 없이 찾고 부르는 쪽이 결과를 갖는 것과 같은 나눔).
     */
    class SW_API SystemFontLocator
    {
    public:
        SystemFontLocator()                                      = default;
        SystemFontLocator( const SystemFontLocator& )            = delete;
        SystemFontLocator& operator=( const SystemFontLocator& ) = delete;

        /**
         * @brief 파일 이름으로 시스템 폰트 파일을 찾습니다. 없으면 빈 문자열입니다. 여러 스레드가 함께 불러도 됩니다.
         * @details 폴더 바로 아래를 먼저 보고, 리눅스는 하위 폴더까지 훑는다(배포판이 `truetype/<패밀리>/` 처럼 나누며, 훑은 결과는 이 값이 한 번 캐시한다).
         *          이름 비교는 대소문자를 가리지 않는다.
         */
        AbsolutePath findSystemFontFile( string_view fileName ) const;

    private:
        /**
         * @brief 이 플랫폼의 시스템 폰트 폴더들입니다(있는 것만).
         * @details Windows 는 `%WINDIR%/Fonts` 와 사용자 폰트 `%LOCALAPPDATA%/Microsoft/Windows/Fonts` 이고, 리눅스는 `/usr/share/fonts`, `/usr/local/share/fonts`,
         *          `~/.local/share/fonts` 이다. 비공개다 - 폴더 바로 아래만 보는 찾기가 다시 생기지 않게 한다(리눅스는 하위 폴더에 둔다).
         */
        static vector<AbsolutePath> getSystemFontFolders();

#if defined( SW_PLATFORM_LINUX )
        /** @brief 하위 폴더 색인에서 @p fileName(대소문자 무시)의 경로를 찾습니다. 처음 부를 때 색인을 채웁니다. 없으면 빈 글입니다. */
        AbsolutePath findInRecursiveIndex( string_view fileName ) const SW_EXCLUDES_LOCK( _mutex );

    private:
        mutable mutex                                                  _mutex;
        mutable bool _bIndexBuilt                                      SW_GUARDED_BY( _mutex ){ false };
        mutable unordered_map<string, AbsolutePath> _mapFileNameToPath SW_GUARDED_BY( _mutex ); ///< 소문자 파일 이름 → 경로(앞 폴더가 이긴다)
#endif
    };
} // namespace sw
