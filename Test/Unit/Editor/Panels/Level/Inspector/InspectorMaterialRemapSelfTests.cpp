/**
 * @file InspectorMaterialRemapSelfTests.cpp
 * @brief 인스펙터 머티리얼 리맵 절의 에디터 자체 테스트입니다. 작업 도메인의 머티리얼 둘인 glTF 를 임포트하고 Extract Materials · 리맵 지우기를 인스펙터 모델로 부른 뒤,
 *        에디터의 다시 임포트(핫 리로드 임포트 잡)가 슬롯을 손 머티리얼로 돌렸다가 모델이 만든 머티리얼로 되돌리는지 확인합니다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/ModelImport/ModelMaterialExtract.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Level/Inspector/Model/InspectorImportEditModel.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Unit/Editor/Base/Asset/ModelImport/ModelImportMaterialTestAccess.h"
#include "Unit/Editor/Base/Asset/ModelImport/ModelMaterialExtractTestAccess.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( InspectorMaterialRemapSelfTests )

    namespace
    {
        struct InspectorMaterialRemapSelfTestsInternal
        {
            /** @brief 작업 도메인 이름입니다(원본 `scratch/raw/<이름>`, 산출물 · 꺼낸 머티리얼 `scratch/<이름>`). */
            static constexpr const utf8* kDomain = "selftestextract";
            /** @brief 원본 에셋 id 입니다. */
            static constexpr const utf8* kSourceID = "scratch/raw/selftestextract/models/pair.gltf";
            /** @brief 다시 임포트는 핫 리로드 임포트 잡이 한다. 에디터가 멈출 때마다 다시 보는 최대 횟수입니다(단계마다). */
            static constexpr uint32 kMaxWaitSteps = 30;

            /** @brief 진행 단계입니다. */
            enum class Phase : uint8
            {
                WaitExtracted, ///< 꺼낸 뒤 다시 임포트가 슬롯을 손 머티리얼로 돌리기를 기다린다
                WaitCleared,   ///< 리맵을 지운 뒤 슬롯이 모델이 만든 머티리얼로 돌아오기를 기다린다
            };

            struct MaterialRemapTestState
            {
                static test::TestStep runExtractAndClear( test::TestStepContext& context )
                {
                    MaterialRemapTestState& testState = context.getTestState<MaterialRemapTestState>();
                    if ( context.getStepIndex() == 0 )
                        return testState.start( context );
                    string woodText;
                    (void)FileUtil::readOptionalTextFile( ModelImportMaterial::makeSlotPath( testState._sideFolder, "wood" ), woodText ); // 다시 임포트가 바꿔 쓰는 사이라 못 읽으면 다음에 다시 본다
                    const string wood      = DataInheritance::findBasePath( woodText );
                    const string woodRemap = DataInheritance::findBasePath( sw::editor::ModelImportMaterialTestAccess::makeRemapMaterialText( "wood", testState._woodRemap ) ); // 부모 참조는 에셋 id 로 풀려 나온다
                    if ( testState._phase == Phase::WaitExtracted )
                    {
                        const bool bApplied = wood == woodRemap;
                        if ( bApplied == false && context.getStepIndex() - testState._phaseStep < kMaxWaitSteps )
                            return test::TestStep::WaitStable;
                        if ( context.expect( bApplied, "the reimport after Extract Materials did not point the slot at the extracted material" ) == false )
                            return testState.finish();
                        (void)testState._model.refresh( kSourceID );
                        if ( context.expect( testState._model.clearMaterialRemap( string_view{} ), "Clear All Remaps failed" ) == false )
                            return testState.finish();
                        testState._phase     = Phase::WaitCleared;
                        testState._phaseStep = context.getStepIndex();
                        return test::TestStep::WaitStable;
                    }
                    const bool bReverted = wood.empty() == false && ( wood == woodRemap ) == false; // 만든 머티리얼은 엔진 견본을 부모로 든다
                    if ( bReverted == false && context.getStepIndex() - testState._phaseStep < kMaxWaitSteps )
                        return test::TestStep::WaitStable;
                    (void)context.expect( bReverted, "the reimport after clearing the remap did not bring back the generated material" );
                    (void)testState._model.refresh( kSourceID );
                    const bool bNoRemap = testState._model.getMaterialSlots().size() == 2 && testState._model.getMaterialSlots()[0]._material.empty() && testState._model.getMaterialSlots()[1]._material.empty();
                    (void)context.expect( bNoRemap, "the material table still shows a remap after Clear All Remaps" );
                    (void)context.expect( FileUtil::exists( sw::editor::ModelMaterialExtractTestAccess::makeExtractPath( testState._sourcePath, "wood" ) ), "clearing the remap removed the extracted material" );
                    return testState.finish();
                }

            private:
                /** @brief 원본을 쓰고 임포트한 뒤 인스펙터 모델로 꺼냅니다. */
                test::TestStep start( test::TestStepContext& context )
                {
                    const AbsolutePath& scratch = AssetPaths::getScratchFolderPath();
                    _sourcePath                 = scratch.join( AssetPaths::getDomainName( AssetDomainRole::ImportSource ) ).join( kDomain ).join( "models/pair.gltf" );
                    const AbsolutePath meshPath = ModelImporter::makeImportedModelPath( AssetPaths::findContentRootOf( _sourcePath ).value_or( AbsolutePath{} ), _sourcePath );
                    _sideFolder                 = ModelImporter::makeImportedSideFolder( meshPath );
                    if ( context.expect( writeSource(), "could not write the probe glTF" ) == false )
                        return finish();
                    if ( context.expect( ModelImporter::importModel( editor::EditorSubsystem::getSubsystem<AssetPaths>(), _sourcePath, ModelImportRule{}, meshPath ), "the probe glTF did not import" ) == false )
                        return finish();
                    (void)_model.refresh( kSourceID );
                    const vector<ModelMaterialSlot>& listSlot = _model.getMaterialSlots();
                    const bool                       bTwoEmptySlots = listSlot.size() == 2 && listSlot[0]._material.empty() && listSlot[1]._material.empty();
                    if ( context.expect( bTwoEmptySlots, "the material table does not show the two generated slots" ) == false )
                        return finish();
                    if ( context.expect( _model.extractMaterials(), "Extract Materials failed" ) == false )
                        return finish();
                    (void)_model.refresh( kSourceID );
                    for ( const ModelMaterialSlot& slot : _model.getMaterialSlots() )
                    {
                        if ( slot._slot == "wood" )
                            _woodRemap = slot._material;
                    }
                    if ( context.expect( _woodRemap.empty() == false && FileUtil::exists( sw::editor::ModelMaterialExtractTestAccess::makeExtractPath( _sourcePath, "wood" ) ), "Extract Materials wrote no hand material or remap" ) == false )
                        return finish();
                    _phase     = Phase::WaitExtracted;
                    _phaseStep = context.getStepIndex();
                    return test::TestStep::WaitStable;
                }

                /** @brief 삼각형 둘(머티리얼 나무 · 돌, 나무만 기본색 텍스처)인 glTF 와 서술을 씁니다. 텍스처는 커밋한 원본 이미지를 베낀다(다시 임포트가 읽는다). */
                bool writeSource() const
                {
                    const AbsolutePath       modelFolder = _sourcePath.getParent();
                    const AbsolutePath       imagePath   = modelFolder.getParent().join( "textures/pair/wood.png" );
                    const optional<DiskPath> image       = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( "raw/editor/textures/splash.png" );
                    const bool               bImageCopied = image.has_value() && FileUtil::ensureParentFolderExists( imagePath ).has_value() && FileUtil::copyFile( *image, imagePath ).has_value();
                    // 텍스처 임포트는 쓰임을 선언하지 않은 원본을 거절한다 — 베낀 이미지의 서술에 쓰임을 적는다(새 GUID, 원본 서술은 베끼지 않는다).
                    AssetImportOverride typeOverride;
                    typeOverride._key   = string( TextureImportConfig::kTypeKey );
                    typeOverride._value = R"("Color")";
                    if ( bImageCopied == false || AssetMeta::saveSidecar( imagePath, AssetGUID::create(), { typeOverride } ) == false )
                        return false;
                    const float32 arrPosition[18]{ 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1 };
                    if ( FileUtil::writeFile( modelFolder.join( "pair.bin" ), { reinterpret_cast<const uint8*>( arrPosition ), sizeof( arrPosition ) } ).has_value() == false )
                        return false;
                    const string_view json = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0 ] } ], "nodes": [ { "mesh": 0 } ],
                        "buffers": [ { "uri": "pair.bin", "byteLength": 72 } ],
                        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 36 } ],
                        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                                       { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] } ],
                        "images": [ { "uri": "../textures/pair/wood.png", "mimeType": "image/png" } ],
                        "textures": [ { "source": 0 } ],
                        "materials": [ { "name": "Wood", "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 }, "metallicFactor": 0 } }, { "name": "Stone", "pbrMetallicRoughness": { "baseColorFactor": [ 0.5, 0.5, 0.5, 1 ] } } ],
                        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "material": 0 }, { "attributes": { "POSITION": 1 }, "material": 1 } ] } ] })";
                    return FileUtil::writeFile( _sourcePath, json ).has_value() && AssetMeta::saveSidecar( _sourcePath, AssetGUID::create() );
                }

                /** @brief 작업 도메인의 원본 · 산출물 · 꺼낸 머티리얼을 지웁니다. */
                test::TestStep finish() const
                {
                    const AbsolutePath& scratch = AssetPaths::getScratchFolderPath();
                    (void)FileUtil::removeFolder( scratch.join( AssetPaths::getDomainName( AssetDomainRole::ImportSource ) ).join( kDomain ) ); // 지우지 못한 작업 도메인은 다음 실행의 정리가 지운다
                    (void)FileUtil::removeFolder( scratch.join( kDomain ) );
                    return test::TestStep::Done;
                }

            private:
                InspectorImportEditModel _model; // 인스펙터와 같은 편집 모델 — 꺼내기 · 지우기 · 다시 임포트가 같은 길이다
                AbsolutePath             _sourcePath;
                AbsolutePath             _sideFolder;
                string                   _woodRemap;
                uint32                   _phaseStep{ 0 };
                Phase                    _phase{ Phase::WaitExtracted };
            };
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( InspectorMaterialRemapSelfTests )

    SW_EDITOR_SELF_TEST( inspector, materialRemapExtractAndClear, &InspectorMaterialRemapSelfTestsInternal::MaterialRemapTestState::runExtractAndClear )

    SW_TEST_FILE_END()
} // namespace sw::editor
