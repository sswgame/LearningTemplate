/**
 * @file InspectorImportEditModel.h
 * @brief 인스펙터의 Import Settings 절 모델입니다 — 고른 원본(모델 · 텍스처)의 해석한 임포트 설정을 값마다 "폴더 규칙 · 서술 예외" 표시와 함께 내고,
 *        고친 값은 그 에셋 서술(`.meta` 의 `_listImportOverride`)에 차이로 써 그 원본만 다시 임포트합니다. ImGui 를 모릅니다(MVVM 계약).
 * @details 유니티 `.meta` 임포터 블록을 인스펙터가 고치는 것, 언리얼 `UAssetImportData` 를 Details 가 보이는 것과 같은 자리다(설계 M3). 기본값은 폴더 규칙이 주고
 *          서술은 차이만 든다(우선순위 프리셋 < 규칙 < 서술). 검증은 임포터의 해석(`resolveRule`)이 한다 — 해석이 지는 예외는 쓰지 않는다(폴백 없음).
 *          서술 쓰기는 되돌리기 한 단계다(서술 글 전 · 후, 데이터 단계 `restoreMetaText` — 되돌려도 다시 임포트한다). 씬은 dirty 가 아니다.
 *          모델 원본이면 머티리얼 슬롯 표(리맵)와 꺼내기(Extract Materials) · 리맵 지우기도 맡는다(유니티 Model Importer 의 Materials 탭).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Common/Asset/ModelImport/ModelMaterialExtract.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AssetImportOverride;
    struct AssetMeta;
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    class UndoAssetRef;

    /** @brief 임포트 설정 한 줄입니다 — 칸 이름(규칙 파일 · 서술과 같은 키), 해석한 값 글, 서술 예외인지. */
    struct InspectorImportRow
    {
        string _key;            ///< 규칙 파일 키("generateMips" · "animationCodec")
        string _valueText;      ///< 해석한 값(예외면 서술의 JSON 값 글, 아니면 규칙 값의 표시 글)
        uint8  _bOverride{ 0 }; ///< 서술의 예외가 정한 값이다
    };

    /**
     * @class InspectorImportEditModel
     * @brief 고른 원본 하나의 임포트 설정입니다. 인스펙터 패널이 하나 들고 프레임마다 `refresh` 한다 — 에셋 · 서술 글이 그대로면 다시 읽지 않는다.
     */
    class SW_EDITOR_API InspectorImportEditModel
    {
    public:
        /**
         * @brief 에셋 id @p assetID 가 서술을 가진 모델(`raw/<x>/models/`) · 텍스처(`raw/<x>/textures/`) 원본이면 설정을 모읍니다. 아니면 false 이고 비웁니다.
         * @details 같은 에셋이고 서술 글이 같으면 다시 해석하지 않는다(설정 파일은 에셋을 바꿀 때 다시 읽는다).
         */
        bool                              refresh( string_view assetID );
        const string&                     getAssetID() const { return _assetID; }
        const string&                     getRuleName() const { return _ruleName; } ///< 맞은 폴더 규칙 이름. 비면 기본값(맞는 규칙 없음)
        const string&                     getError() const { return _error; }       ///< 해석 · 쓰기 오류(영어 한 문장). 비면 없음
        const vector<InspectorImportRow>& getRows() const { return _listRow; }

        /**
         * @brief 칸 @p key 의 예외를 글 @p valueText(`false` · `raw` · `0.5`)로 씁니다. JSON 값이 아닌 글은 문자열로 봅니다. 해석이 지면 쓰지 않고 `getError` 에 이유를 두고 false 입니다.
         * @details 서술을 쓰고 되돌리기 한 단계를 남기고 그 원본을 다시 임포트한다. 값이 규칙과 같아도 예외로 남는다(지우기는 `clearOverride`).
         */
        [[nodiscard]] bool setOverride( string_view key, string_view valueText );
        /** @brief 칸 @p key 의 예외를 지워 폴더 규칙 값으로 돌아갑니다. 예외가 없으면 할 일이 없고 true 입니다. */
        [[nodiscard]] bool clearOverride( string_view key );

        /** @brief 모델 원본의 머티리얼 슬롯 표입니다(리맵한 슬롯은 손 머티리얼 참조를 든다). 모델이 아니면 비어 있다. */
        const vector<ModelMaterialSlot>& getMaterialSlots() const { return _listMaterialSlot; }
        /**
         * @brief 리맵이 없는 슬롯을 손 머티리얼로 꺼내고 서술의 리맵에 적은 뒤 그 원본을 다시 임포트합니다(`ModelMaterialExtract::extract`, 유니티 Extract Materials).
         * @details 되돌리기 단계는 남기지 않는다. 꺼낸 파일은 손 에셋으로 남고, 슬롯을 되돌리는 길은 리맵 지우기다(유니티도 꺼낸 머티리얼을 지우지 않는다). 지면 `getError` 에 이유를 둔다.
         */
        [[nodiscard]] bool extractMaterials();
        /** @brief 슬롯 @p slot 의 리맵을 지워(빈 글이면 모두) 모델이 만든 머티리얼로 돌아갑니다. 서술을 쓰고 되돌리기 한 단계를 남기고 다시 임포트한다. 지울 줄이 없으면 true 입니다. */
        [[nodiscard]] bool clearMaterialRemap( string_view slot );

        /** @brief 되돌리기 · 다시 하기의 데이터 단계입니다 — 원본 @p source(정체성으로 든다)의 서술을 글 @p metaText 로 되돌리고 그 원본을 다시 임포트합니다. 원본을 지웠으면 쓰지 않는다. */
        static void restoreMetaText( const UndoAssetRef& source, const string& expectedText, const string& metaText );

    private:
        /** @brief 원본 종류입니다(규칙 파일이 다르다). */
        ENUM()
        enum class SourceKind : uint8
        {
            None,
            Model,
            Texture,
        };

        /** @brief @p assetID 의 원본 종류입니다(원본 폴더 마디로 가른다). */
        static SourceKind findSourceKind( string_view assetID );
        /** @brief 지금 서술 글과 예외 목록으로 규칙을 해석해 행을 다시 짓습니다. */
        void rebuild( const vector<AssetImportOverride>& listOverride );
        /** @brief 규칙 값 @p pRule(타입 @p ruleType)의 칸마다 행을 더합니다. 예외 칸은 서술의 글을 보인다. */
        void appendRows( const TypeInfo& ruleType, const void* pRule, const vector<AssetImportOverride>& listOverride );
        /** @brief 예외 목록 @p listOverride 를 해석해 보고, 맞으면 서술을 그것으로 써 되돌리기에 남깁니다. */
        [[nodiscard]] bool writeOverrides( const vector<AssetImportOverride>& listOverride, string_view undoLabel );
        /** @brief 고친 서술 @p meta 를 쓰고 되돌리기 한 단계(@p undoLabel)를 남깁니다. 글이 같으면 쓰지 않고 true 입니다. */
        [[nodiscard]] bool writeMeta( const AssetMeta& meta, string_view undoLabel );
        /** @brief 모델 원본이면 머티리얼 슬롯 표를 다시 모읍니다. 읽지 못하면 표를 비우고 `getError` 에 이유를 둔다. */
        void rebuildMaterialSlots();
        /**
         * @brief 규칙 파일을 읽고 예외 목록 @p listOverride 로 규칙을 해석합니다. 해석 오류를 돌려주고, 없으면 빈 글입니다.
         * @param bFillRows true 면 맞은 규칙 이름과 칸 행을 채운다(`rebuild`). 쓰기 앞 검사는 false 로 오류만 본다.
         */
        string resolve( const vector<AssetImportOverride>& listOverride, bool bFillRows );
        /** @brief 지금 서술 글을 @p outMeta 에 읽습니다. 원본이 아니거나 읽지 못하면 false 입니다. */
        bool readMeta( AssetMeta& outMeta ) const;

    private:
        string                     _assetID{};
        string                     _metaText{}; ///< 마지막으로 해석한 서술 글(같으면 다시 해석하지 않는다)
        string                     _ruleName{};
        string                     _error{};
        vector<InspectorImportRow> _listRow{};
        vector<ModelMaterialSlot>  _listMaterialSlot{};
        SourceKind                 _kind{ SourceKind::None };
        uint64                     _seenContentSerial{ 0 }; ///< `_metaText` 를 읽을 때의 `AssetHotReloadSubsystem::getContentChangeSerial`. 같으면 디스크를 다시 읽지 않는다
    };
} // namespace sw::editor
