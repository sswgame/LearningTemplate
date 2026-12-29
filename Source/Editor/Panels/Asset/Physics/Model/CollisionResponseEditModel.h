/**
 * @file CollisionResponseEditModel.h
 * @brief 충돌 응답 표 편집의 상태와 명령입니다 — 물리 설정(`physics_settings.xml`)의 프로필 × 채널 응답 격자를 보고 칸마다 막음 · 겹침 · 무시를 고칩니다. ImGui 를 모릅니다.
 * @details 문서는 파일 원문 그대로다 — 주석 · 자산 줄을 지키려고 원문을 고친다(`CatalogXMLText`), 고친 원문을 다시 읽어 `PhysicsSettings` 로 검사한다(틀리면 고치지 않는다).
 *          칸을 고치면 프로필의 `_listResponse` 에 그 채널 줄을 두거나(값이 채널 기본과 다를 때) 뺀다(같을 때) — 적힌 줄은 늘 기본과 다른 값만이다(언리얼 프리셋 편집과 같다).
 *          되돌리기는 문서 패널의 원문 단계다(`captureText` · `applyText`, 편집 알림은 `DocumentEditRecorder`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Engine/World/Physics/Collision/CollisionLayers.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;

    /** @brief 읽은 물리 설정 원문과 그것을 읽은 표입니다(`CollisionResponseEditModel::readDocument` 가 채운다). */
    struct CollisionResponseDocument
    {
        string          _text{};
        PhysicsSettings _physicsSettings{};
        CollisionLayers _layers{}; ///< `_physicsSettings` 에서 한 번 만든 프로필 쌍 응답(표를 읽을 때만 다시 만든다)
    };

    /** @class CollisionResponseEditModel @brief 파일 머리말 참고. 문서 읽기는 기반의 `loadDocument( 에셋 id )` 다. 파일이 없으면 `Missing`(빈 표), 물리 설정으로 틀리면 `Invalid`(열린 표 그대로)이다. */
    REFLECT( DevReflect )
    class CollisionResponseEditModel final : public EditorDocumentModel<CollisionResponseDocument>
    {
    public:
        REFLECT_BODY( DevReflect );
        CollisionResponseEditModel();

        /** @brief 원문을 디스크 파일 @p diskPath 에 씁니다. 실패하면 상태 줄에 까닭을 두고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& diskPath );

        string captureText() const { return _text; }
        /** @brief 되돌리기 단계의 원문을 적용합니다. 읽히지 않으면 오류를 남기고 열린 원문 · 표를 그대로 두며 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );

        const PhysicsSettings& getPhysicsSettings() const { return _physicsSettings; }
        /** @brief 프로필 쌍의 응답 표입니다. 문서를 읽을 때 한 번 만들어 프레임마다 다시 만들지 않는다. */
        const CollisionLayers& getCollisionLayers() const { return _layers; }

        /** @brief 프로필 @p profileIndex 가 채널 @p channelIndex 에 주는 응답입니다(적지 않았으면 채널 기본). */
        CollisionResponse getResponse( uint32 profileIndex, uint32 channelIndex ) const;
        /** @brief 그 칸이 채널 기본 응답을 쓰는지(프로필에 줄이 없는지)입니다. */
        bool isDefaultResponse( uint32 profileIndex, uint32 channelIndex ) const;
        /**
         * @brief 칸 하나의 응답을 @p response 로 둡니다. 바꿨으면 되돌리기 이름으로 알리고 true 입니다(같은 값 · 범위 밖 · 원문을 고칠 수 없으면 false, 까닭은 상태 줄).
         */
        bool setResponse( uint32 profileIndex, uint32 channelIndex, CollisionResponse response );
        /** @brief 칸을 다음 응답으로 돌립니다(막음 → 겹침 → 무시 → 막음). 바꿨으면 true 입니다. */
        bool cycleResponse( uint32 profileIndex, uint32 channelIndex );
        /** @brief 칸을 채널 기본 응답으로 되돌립니다(줄을 뺀다 — R10 휠클릭). 바꿨으면 true, 이미 기본이거나 범위 밖이면 false 입니다. */
        bool resetResponse( uint32 profileIndex, uint32 channelIndex );
        /** @brief @p text 가 응답의 열거자 이름(물리 설정 파일의 철자, `EnumNameCache::getEnumName` 이 쓰는 글)이면 @p outResponse 에 담고 true 입니다(앞뒤 공백 무시). */
        [[nodiscard]] static bool parseResponse( string_view text, CollisionResponse& outResponse );
        /** @brief 연 문서가 없을 때 여는 프로젝트 물리 설정의 에셋 경로입니다(엔진이 기동 때 읽는 표 — `EngineDefaultAssets::_physicsSettings`). View 가 엔진 설정 헤더를 보지 않게 Model 이 돌려준다. */
        [[nodiscard]] static const string& getProjectDocumentPath();

    private:
        expected<ReadResult, string> readDocument( string_view path, CollisionResponseDocument& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, CollisionResponseDocument&& staged, ReadResult result ) noexcept override;
        /** @brief 원문 @p text 를 물리 설정으로 읽습니다. 읽지 못하면 까닭(상태 줄 글)이 오류입니다. */
        [[nodiscard]] static expected<CollisionResponseDocument> parseText( string text );
        /** @brief 원문 @p text 가 물리 설정으로 읽히면 원문과 표를 바꾸고 true 입니다. 아니면 그대로 두고 상태 줄에 까닭을 둡니다. */
        [[nodiscard]] bool acceptText( string text );

    private:
        PROPERTY( NoSave )
        string          _text;
        PhysicsSettings _physicsSettings;
        CollisionLayers _layers;
    };
} // namespace sw::editor
