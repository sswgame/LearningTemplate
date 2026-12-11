/**
 * @file SceneKey.h
 * @brief 씬 매니저가 아는 씬 하나(활성 씬 또는 미리보기 씬)를 가리키는 값입니다. 어느 씬에도 없으면 이 값이 아니라 `optional<SceneKey>` 의 빈 값입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <type_traits>

namespace sw
{
    /**
     * @class SceneKey
     * @brief 되돌리기 단계 · 편집 요청처럼 프레임을 넘겨 씬을 다시 찾는 기록이 드는 씬 열쇠입니다(`SceneSubsystem::findSceneKeyOf` 로 짓고 `findScene` 으로 풉니다).
     * @details 미리보기 키 0 이 "미리보기 씬이 아님" 이라 활성 씬과 "어느 씬에도 없음" 이 한 값이었다. 그래서 씬 밖 오브젝트의 기록이 활성 씬에서 같은 id 의 다른 오브젝트를 찾았다.
     *          없음은 이 형식에 두지 않는다. 바이트 그대로 되돌리기 인자에 적히므로 단순 복사 형식이고, 기본값은 인자를 읽어 들일 자리 때문에 둔 활성 씬이다.
     *          언리얼 트랜잭션은 레벨 객체 경로로, 유니티 Undo 는 인스턴스 id 로 씬을 가린다. 이 엔진은 오브젝트 id 가 씬마다 따로라 씬 열쇠를 함께 든다.
     *          렌더러를 고르는 열쇠(활성 · 미리보기 · 화면 밖 캡처)도 이 형식 하나다. 캡처 키는 미리보기 키 공간의 윗 비트(`OffscreenSceneRenderers::kCaptureSceneKeyBit`)를 써 씬 매니저가 찾지 못하고, 렌더러 표는 키를 맞대어 보기만 하니 형식을 나누지 않는다.
     *          미리보기 뷰 요청(`PreviewSceneView`)이 에디터 C ABI 를 넘으므로 uint32 하나와 같은 배치를 지킨다(아래 static_assert).
     */
    class SceneKey
    {
    public:
        /** @brief 활성 씬입니다. 값을 읽어 채울 자리(되돌리기 인자 · 목록)가 기본값으로 쓴다. */
        constexpr SceneKey() = default;

        /** @brief 활성 씬입니다. */
        [[nodiscard]] static constexpr SceneKey makeActive() { return SceneKey{}; }
        /** @brief 미리보기 씬 키 @p previewKey(`SceneSubsystem::getPreviewSceneKey`, 1 부터)의 씬입니다. 0 은 미리보기 씬이 아니라 멈춘다. */
        [[nodiscard]] static SceneKey makePreview( uint32 previewKey )
        {
            SW_ASSERT( previewKey != 0 && "SceneKey::makePreview needs a preview scene key (1 or more)" );
            SceneKey key;
            key._previewKey = previewKey;
            return key;
        }

        [[nodiscard]] constexpr bool isActive() const { return _previewKey == 0; }
        /** @brief 미리보기 씬 키입니다. 활성 씬이면 0 입니다. */
        [[nodiscard]] constexpr uint32 getPreviewKey() const { return _previewKey; }

        [[nodiscard]] constexpr bool operator==( const SceneKey& other ) const { return _previewKey == other._previewKey; }
        [[nodiscard]] constexpr bool operator!=( const SceneKey& other ) const { return _previewKey != other._previewKey; }

    private:
        uint32 _previewKey{ 0 }; ///< 0 이면 활성 씬
    };

    static_assert( std::is_trivially_copyable<SceneKey>::value && sizeof( SceneKey ) == sizeof( uint32 ), "SceneKey crosses the editor ABI as one uint32" );
} // namespace sw
