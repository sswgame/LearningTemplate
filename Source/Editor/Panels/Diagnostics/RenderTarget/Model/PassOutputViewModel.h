/**
 * @file PassOutputViewModel.h
 * @brief 뷰 패스 하나의 출력을 나눠 보이고 한 점의 값을 모두 읽는 ViewModel 입니다 — 렌더 타깃 창의 나눠 보기(G버퍼 · 패스별 중간 텍스처)와 씬 뷰 · 게임 뷰의 픽셀 값이 함께 씁니다. ImGui 를 모릅니다.
 * @details 보는 것은 프레임 끝의 첨부가 아니라 그 패스 직후의 사본이다(`PassCapture`). G버퍼 첨부는 명세의 뜻으로 풀어 채널마다 한 장으로(언리얼 Buffer Visualization Overview), 나머지는 텍스처 그대로 한 장이다.
 *          패스는 한 번에 하나이고 창들이 같은 것을 본다(`RenderTargetRegistrySubsystem::getCapturedPass`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Dev/Tools/Client/Render/RenderTargetReadback.h"

#include "Editor/Panels/Diagnostics/RenderTarget/Model/GBufferTexelDecoder.h"
#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"

#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetInfo.h"

namespace sw
{
    class RenderTargetRegistrySubsystem;
} // namespace sw

namespace sw::editor
{
    /** @struct PassOutputTile @brief 나눠 보기의 그림 한 장입니다. */
    struct PassOutputTile
    {
        string  _label;          ///< 첨부 또는 G버퍼 채널의 이름
        string  _targetName;     ///< 그림이 온 렌더 타깃 목록의 이름(누르면 그 타깃을 연다)
        void*   _pTextureID{};   ///< ImGui 이미지 id. 아직 없으면 nullptr
        float32 _aspect{ 1.0f }; ///< 가로 / 세로
    };

    /** @struct PassOutputValue @brief 한 점에서 읽은 값 한 줄입니다. */
    struct PassOutputValue
    {
        string _name;
        float4 _value{};
        uint32 _componentCount{ 0 };
    };

    /** @struct PassOutputViewState @brief 나눠 보기가 한 프레임 그릴 값입니다. */
    struct PassOutputViewState
    {
        vector<string>         _listPass{}; ///< 고를 수 있는 패스(파이프라인 순서)
        vector<PassOutputTile> _listTile{};
        string                 _passName{};     ///< 보는 패스(없으면 빈 글)
        uint32                 _tileWidth{ 0 }; ///< 그림을 그릴 폭(px). 창이 적고 모델이 그 폭으로 만든다
    };

    /** @class PassOutputViewModel @brief 보는 패스의 사본 목록과 CPU 읽기, 그림을 듭니다. */
    class PassOutputViewModel
    {
    public:
        PassOutputViewModel() = default;

        /** @brief 패스를 계속 뜨게 하고 값을 읽어 나눠 보기 @p inoutState 를 채웁니다. 나눠 보기를 그리는 프레임마다 한 번 부른다. */
        void gather( PassOutputViewState& inoutState );
        /** @brief 그림 없이 값만 읽습니다(씬 뷰 · 게임 뷰의 픽셀 값). 보는 프레임마다 한 번 부른다. */
        void gatherValues();
        /** @brief 볼 패스를 고릅니다. 다른 창도 같은 패스를 본다. */
        static void selectPass( const string& passName );
        /** @brief 그림 등록을 놓습니다. 패널 shutdown 과 나눠 보기를 끌 때 부른다. */
        void release();

        /** @brief 그림 안의 점 @p uv([0, 1])에서 이 패스의 출력과 깊이를 모두 읽습니다. 읽은 것이 없으면 false 입니다. 먼저 출력 목록을 비운다. */
        [[nodiscard]] bool readValues( const float2& uv, vector<PassOutputValue>& outListValue ) const;

    private:
        /** @struct TileImage @brief G버퍼 채널에서 만든 그림 한 장입니다. */
        struct TileImage
        {
            GBufferTile        _tile{};
            EditorViewCPUImage _image;
        };

        /** @struct Source @brief 이 패스의 출력(또는 깊이) 하나와 그 읽기입니다. */
        struct Source
        {
            RenderTargetInfo                     _info;
            const GBufferLayout::AttachmentDesc* _pDesc{ nullptr }; ///< G버퍼 첨부면 명세
            EditorViewImageRegistration          _liveImage;        ///< G버퍼 첨부가 아닌 출력을 텍스처 그대로 보인다
            vector<TileImage>                    _listTileImage;
            RenderTargetReadback                 _readback{};      ///< 마지막으로 읽은 것
            uint32                               _imageWidth{ 0 }; ///< `_listTileImage` 를 만든 폭. 0 이면 다시 만든다
        };

        /** @brief 볼 패스를 정하고 목록이 바뀌었으면 출력을 다시 모읍니다. */
        void syncSources( RenderTargetRegistrySubsystem& registry );
        /** @brief 고른 것이 없을 때 볼 패스입니다 — G버퍼를 쓰는 패스, 없으면 화면에 나가는 첨부를 이번에 마지막으로 쓴 패스. */
        [[nodiscard]] static string findDefaultPass( const vector<RenderTargetInfo>& listTarget, const vector<string>& listPass );
        /** @brief 출력을 차례로 하나씩 CPU 로 읽습니다. 처음 한 바퀴를 다 읽을 때까지는 다음 프레임을 청합니다. */
        void syncReadback( RenderTargetRegistrySubsystem& registry );
        /** @brief 새로 읽은 출력의 그림을 다시 만들고 등록을 맞춥니다. */
        void syncImages( uint32 tileWidth );

    private:
        vector<Source> _listSource;
        vector<string> _listPass;
        string         _passName;
        uint64         _generation{ 0 };    ///< 출력을 모은 레지스트리 세대
        size_t         _readIndex{ 0 };     ///< 읽는 차례인 출력
        uint32         _pendingSerial{ 0 }; ///< 기다리는 읽기 요청. 0 이면 없다
    };
} // namespace sw::editor
