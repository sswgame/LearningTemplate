# Rendering

렌더 파이프라인 · 패스 XML, 머티리얼 · 머티리얼 그래프, 셰이더 · RHI 를 고칠 때의 규칙. 파이프라인 XML 에 적힌 값이 곧 실행되는 값이다. 실행이 받아 줄 수 없는 조합은 읽기 오류다(로드 강제: `RenderPipelineAsset::validate` · `findInvalidReason`. enum 철자, 표가 끄기만 허락한 칸을 켠 XML, 그래프 순환, 입력 계약 밖 엔진 역할을 읽는 셰이더 `getReadableRoleMask`). 패스 종류 표(`RenderPassTypeInfo` 의 줄, 데이터)는 내부 슬롯 · 비운 칸의 기본값 · 머티리얼에 내줄 범위만 정한다. 셰이더 이름은 [NamingCpp](NamingCpp.md), 플랫폼 차이는 [Platform](Platform.md).

## 파이프라인 XML

### 파일

| 파일 | 하는 일 |
|---|---|
| `<도메인>/pipelines/**/*.xml` (`RenderPipelineDesc`) | 첨부, 패스 그래프, 패스별 PSO 설정 |
| `engine/render/*.renderfeature.xml` (`RenderFeatureDesc`) | 여러 파이프라인이 함께 쓰는 묶음(`_listRenderFeatureRef`) |
| `engine/render/blend_presets/default.blendpresets.xml` | 블렌드 프리셋. 줄을 더하면 코드 없이 새 프리셋 |
| `engine/render/pass_types/default.passtypes.xml` (`RenderPassTypeTable`) | 패스 종류 표(`_type` 이 고르는 줄). 있는 실행 원형으로 도는 종류는 줄을 더하면 코드 없이 새 종류 |
| `*.material` (`MaterialDef`) | 렌더 상태 칸은 패스와 같은 형식(앞 `_` 와 `b` 를 뗀 이름) |

- 파이프라인 고르기는 `-gv_renderPipeline`(파일 그대로, 요구를 보지 않음) → 엔진 렌더 설정 계열 `_render._listRenderPipeline`(필수, 플랫폼 층 · `RenderQuality.json` 이 목록째 덮는다) 가운데 팩 `_listRequiredRenderFeature` 를 모두 받는 파일을 기본 칸 `_render._defaultRenderPipeline`(필수, 계열 밖 이름은 읽기 오류, 목록을 덮는 층은 함께 적는다), 그다음 목록 차례로 찾는다(`RenderPipelineRequest::choose`). 받는 파일이 없으면 기동 오류다. `-gv_forwardShading` 은 그 계열에서 포워드 파일만 본다(포워드를 고르는 길은 이것 하나). 품질 단계가 바뀌어 고른 경로가 달라지거나 파이프라인 XML 이 다시 읽히면 렌더러가 다시 고른다.
- **기본 파이프라인은 데스크톱이 디퍼드, Android · 웹이 포워드다**(사용자 결정 2027-01-02). 바탕 `Config/Engine/EngineConfig.json` 이 디퍼드를, 플랫폼 층(`Config/Platform/Android` · `Web`)이 포워드 계열을 적는다. 품질 단계는 플랫폼 층보다 뒤라 `RenderQuality.json` 에 파이프라인을 적지 않는다(Android · 웹의 포워드를 덮는다). 셰이딩 경로는 플레이어 설정 화면에 두지 않는다(언리얼 프로젝트 설정 · 유니티 Renderer 에셋 자리).
- 비슷한 파이프라인은 `_base` 로 부모를 가리키고 차이만 적는다([DataInheritance](DataInheritance.md)). 이름이 겹치는 첨부는 오류다. `_listPermutation` · `_listRenderFeatureRef` 는 글이 열쇠라 하나씩 더하고 `<item _op="Remove">` 로 지운다. `_listPermutation` 에는 셰이더가 읽는 define 만 적는다(읽지 않는 이름은 그림은 같고 그 패스의 머티리얼 변형만 한 벌 더 굽는다, 테스트 `RenderPassTypeInfoTest.PipelinePassDefinesAreReadBySomeShader`).
- 뷰 패스 종류는 파이프라인에 한 번이다. `isRepeatableViewPass` 종류(그림자 · Compute · Fullscreen · 장면 색 사본 · 후처리 머티리얼)만 여럿 둔다. 종류 하나의 패스는 `RenderPipelineAsset::findUniquePass( "종류 이름" )` 로만 찾는다(여러 번 두는 종류에 쓰면 오류를 남기고 nullptr 이니 서술로 고른다). PSO 열쇠가 패스 이름이라 패스마다 제 서술로 그린다. 뷰 패스 종류(그림자 포함)를 선언하지 않은 파이프라인에는 그 종류의 PSO 도 머티리얼 변형도 없고 쿠커도 표의 줄과 머티리얼을 곱하지 않는다(포워드의 G버퍼 · 2D 의 그림자). 서술 없이 표만으로 만드는 엔진 슬롯은 `RenderPassTypeInfo::hasEngineGraphicsSlot` 이 정한다(내부 슬롯 · 프레임 패스) — 파이프라인 밖에서 그리는 코드는 내부 슬롯(`_scope="Internal"`)을 부른다. 깊이 프리패스 뒤에 대신 그리는 슬롯은 표에 줄을 적지 않고 받는 줄의 `_depthPrimedSlot` 칸이 만든다: 그 패스의 서술(셰이더 · 진입점 · 퍼뮤테이션 · 렌더 상태 · 머티리얼 거르기)을 그대로 쓰고 깊이 상태만 엔진이 정한다(쓰지 않고 LessEqual). 대신 그리는 것에 칸을 따로 적지 않는다.
- 씬 메시 패스가 그릴 머티리얼은 `_requiredMaterialDefine` · `_excludedMaterialDefine` 이 정한다. 비우면 표의 기본값(G버퍼는 `MATERIAL_FORWARD_ONLY` 를, 그림자는 `MATERIAL_TAG_SHADOW_CAST_OFF` 를 빼고, 메시 외곽선은 `MATERIAL_TAG_OUTLINE` 을 요구)이고, 드로우 · PSO · 쿠커는 `MaterialPassFilter` 하나를 본다.
- 첨부 크기는 프레임 크기 ÷ `_resolutionDivisor` 이거나 고정 `_width` · `_height` 이다(둘을 함께, 배율과 섞지 않는다, 그림자 맵 제외). 기록 첨부는 `_history` 로 섞는 방식을 고른다: 고정 비율 `FixedWeight`(패스가 `FrameGraphExecutor::declarePassHistoryWeight` 로 비율을 적고 정착 조건 `RenderHistoryConvergence` 가 기다린다), 지터 패스(TAA) `Adaptive`, 일부러 남기는 잔상 `Feedback`. 쓰는 패스는 하나이고 그 패스가 끝에 기록으로 복사한다(패스 종류와 무관, TAA · VolumetricClouds 출력은 필수). 첨부는 모두 `_role`(필수, `EngineTextureRole` 이름)을 적는다. 가공 중간 색은 `SourceColor`, 그림자는 `ShadowMap` · `LocalShadowMap` 이고, 엔진은 역할을 이름 · 포맷으로 짐작하지 않는다. 프레임이 이름으로 찾는 장면 깊이 · G버퍼 알베도만 이름이 역할 이름과 같아야 한다(로드 검사).
- 메모리를 아끼는 좁은 색 형식은 첨부의 `_compactFormat` 에 적는다(`_format` 이 품질 상한이고 그대로다). 설정 `graphics.compactColorBuffers`(`gv_compactColorBuffers`, Android 기본 켬)가 켜지고 장치가 `_bR11G11B10Attachment` 면 로더가 만든 좁은 판을 그린다. 복사 패스(`SceneColorCopy` 종류)의 출력은 원본의 형식을 따르니 적지 않는다(복사는 형식을 바꾸지 못한다, 로드 검증). R11G11B10F 는 알파 · 음수가 없어 그것을 담는 첨부에는 적지 않는다.
- 시간 누적은 패스 칸이다. `_historyRole` 은 첫 출력의 지난 기록을 걸 역할 칸(비면 표 기본값, TAA · 볼륨 구름은 `GBufferAlbedo`. 기록을 버리는 프레임은 SourceColor 입력을 건다), `_bTemporalJitter` 는 투영 지터 기준으로 파이프라인에 하나이고 TAA 는 필수다. 기록 출력 패스는 셰이더 칸 `g_TemporalSample`(Halton 자리 · 걸음 시작 · 나눗수)을 받는다. 지터 · 기록을 패스 종류로 찾지 않는다(`findTemporalJitterPass` · `FrameGraphExecutor::bindOutputHistory`).
- 사용자 컴퓨트 패스 `_inputBinding="Name"` 은 루트 상수를 선언 차례로 받는다: 크기 둘 · `g_<출력>Index` · 출력이 기록 첨부면 `g_<출력>HistoryIndex` · 입력마다 `g_<입력>Index` · `_listValue` 마다 `g_<이름>`(`compute_pass.hlsli` 머리말). 입력 수는 루트 상수 32 칸(`SW_ROOT_DWORD_COUNT`)과 머티리얼 텍스처 칸 띠(기록 + 입력 16, `MATERIAL_TEXTURE_COUNT`)가 정하고 깊이 형식도 읽는다. RW 칸 바인딩(기본)은 입력 둘 · 깊이 없음이다.
- 사용자 픽셀 패스는 `_type="Fullscreen"` + `_inputBinding="Name"` + `_shaderPath`. 셰이더는 include 전에 `SW_PASS_CB_USER_PARAMS` 로 PassCB 끝에 같은 이름의 칸(`g_<입력>Index` · `g_<출력>HistoryIndex` · `g_<이름>`)을 적고 `PassTexture::sampleNamed` · `sampleNamedPrevious` 로 읽는다(16 개까지). 에뮬 백엔드(DX11 · GL · 웹)는 입력 · 기록을 머티리얼 칸 띠에 차례로 걸므로 셰이더 머리에 그 수를 `MATERIAL_TEXTURE_COUNT` 로 적는다(없으면 컴파일이 멈춘다). 이름 바인딩 컴퓨트는 `loadNamed` · `getNamedSize`.
- 엔진 상수 칸의 버퍼는 C++ 가 값을 쓰는 때로 고른다(binding_slots.h 1 절): 프레임 시드만이면 FrameCB, 뷰 시드(`applyView*`)만이면 ViewCB, 패스 기록 중 고쳐 쓰면 PassCB. 칸은 `shared/binding/engine_constants.h` 의 그 버퍼 목록에 `X( 형식, 이름 )` 한 줄로만 더한다. 셰이더 필드 `g_<이름>` · C++ 열거 `EngineConstant` · 표 `shaderslot::kArrEngineConstant` 가 거기서 나오고, `binding.hlsli` 의 버퍼 몸통에 필드를 손으로 적지 않는다(패스가 뷰 · 프레임 칸을 고쳐 쓰면 바인더가 알린다). 드로우마다 바뀌는 값은 상수 버퍼에 두지 않고 루트 상수(`FramePassContext::_drawRoot` → 셰이더 `SW_ROOT( g_SwDraw* )`, 32 dword 안)나 인스턴스 버퍼에 싣는다.
- 엔진이 거는 구조 버퍼는 `shared/binding/engine_structured_buffers.h` 의 목록에 `X( 이름, 칸, C++ 원소 바이트 )` 한 줄로만 더한다. C++ 열거 `EngineStructuredBuffer` · 선언 이름 `g_Sw<이름>` · 칸 · 원소 크기 표의 줄 · 굽기 검사의 예약 자리 · PassCB 번호 칸 `g_Sw<이름>Index`(번호 칸이 있는 목록만)가 거기서 나온다. 띠(t4..t15)는 차 있어 새 버퍼는 패스 전용 칸(`SW_SLOT_PASS_SRV`)에 두고, 셰이더는 `SW_DECLARE_STRUCTURED_BUFFER` 로 선언하며 렌더러는 `FrameResourceRegistry::registerBuffer` 로 건다.

### 머티리얼 칸

- 머티리얼은 **적은 칸만** 패스 위에 덮는다. 차례는 패스 → 머티리얼 → 보기 모드 → 컬 반전(`RenderStateOverride::applyTo`), 덮을 범위는 `getMaterialStateScope` 표가 정한다: GBuffer 는 블렌드를, Shadow · DepthPrepass 는 깊이 · 스텐실 · 블렌드를 받지 않는다. 깊이 테스트는 언제나 패스의 값.
- 셰이더 머티리얼 구조체의 칸은 `.material` 에 모두 적는다(채움 칸 `SW_MATERIAL_PADDING( n )` 만 뺀다). 텍스처 칸은 스칼라 uint 이고, 어느 칸이 텍스처인지는 `type="Texture2D"` 같은 선언이 정한다(이름 · 형식으로 짐작하지 않는다, `Material::matchPropertiesToSchema`). 프로퍼티를 적지 않은 머티리얼을 리플렉션으로 채우지 않는다. 머티리얼 버퍼가 없는 배치는 그리지 않는다.
- `surfaceModel` 은 필수(`_base` 로 물려받는다). `MATERIAL_ALPHA_CUTOFF` · `MATERIAL_FORWARD_ONLY` · `MATERIAL_TWO_SIDED` 는 직접 적지 않는다(`alphaMode` · `surfaceModel` · `twoSidedLighting` 칸이 낸다).
- 기능 define(왜곡 · 외곽선 · 변위 · 굴절 · 순서 무관 · 후처리 영역)의 조건은 `MaterialPermutation.cpp` 표 하나에 적는다. 어기면 읽기 오류이고 쿠킹이 멈춘다.
- 셰이더가 읽지 않고 패스 거르기(`_requiredMaterialDefine` · `_excludedMaterialDefine`)나 렌더러만 읽는 이름은 표지다: `MATERIAL_TAG_` 로 시작하게 적는다(`MATERIAL_TAG_OUTLINE` · `MATERIAL_TAG_SHADOW_CAST_OFF` · `MATERIAL_TAG_ORDER_INDEPENDENT` · `MATERIAL_TAG_MESHLET_CULLING`). 표지는 define 과 같은 칸(`_listAlwaysDefine` · 스위치의 `keyword`)에 적고 배치는 가르지만 셰이더 컴파일 define 과 PSO 키(`GPUShaderPermutation::_psoHash`)에 들지 않아(`MaterialPermutation::isMaterialTag`) 표지만 다른 머티리얼이 같은 셰이더 변형과 PSO 객체를 쓴다. `.material` 에 `TAG_` 없는 옛 이름을 적으면 읽기 오류다(`Material.RenamedTag`). 셰이더의 `#if` 가 표지를 물으면 늘 거짓이다(테스트 `RenderPassTypeInfoTest.MaterialTagsNeverReachTheShader`). 유니티의 패스 · 머티리얼 태그 자리다.
- 셰이더가 머티리얼 품질(`MATERIAL_QUALITY`)로 갈래를 고르면 뿌리 머티리얼의 `_alwaysDefines` 에 `MATERIAL_QUALITY_SWITCH` 를 적고, 셰이더는 그 define 이 없는 머티리얼 컴파일을 `#error` 로 멈춘다(본보기 `pbr_lit.hlsl` · `water.hlsl`). 적지 않은 머티리얼은 품질 define 을 받지 않고 품질 단계마다 변형을 굽지 않는다(`Material::computeShaderDefines`, 언리얼의 Quality Switch 노드 자리).
- 순서에 기대는 머티리얼에 `renderQueue` 를 적지 않는다(불투명 띠는 `OpaqueDrawOrder` 가 정한다).
- 인스턴스 모델은 둘이다. 에셋 변형은 자식 머티리얼(`_base` — 렌더 상태 · `alphaMode` · `renderQueue` · 정적 스위치 · 멀티 컴파일 · 값), 실행 중 값은 `MaterialInstance::create`(값 · 텍스처 · 런타임 스위치만, 드로우마다 PSO 를 가르지 않는다). 자식의 `_permutations` 는 부모와 이름으로 합치니 더할 define · 바꿀 스위치만 적는다.
- permutation(변형을 따로 컴파일하는 축)과 define(전처리 값)은 나눠 선언하고, 머티리얼마다 둘 다 지정할 수 있어야 한다(사용자 결정 2027-01-01. 지금 구조는 셰이더 개편에서 맞춘다).
- 머티리얼 칸은 값 `_defines` · 컴파일 축 `_permutations` · 그리기 표시 `_drawFlags`(파라미터 태그와 이름이 겹치지 않게)로 나눈다. 컴파일 축은 머티리얼 파일에 선언한다. 아무 셰이더도 읽지 않는 셰이더 LOD · usage define 은 지운다(사용자 결정 2027-01-01).
- 머티리얼 파라미터의 기본값은 셰이더 쪽 한 곳에 선언하고 `.material` 은 바꿀 값만 적는다. 적지 않은 칸은 기본값을 쓰고, 기본값도 없으면 오류다(사용자 결정 2027-01-01. 지금은 모든 칸을 적어야 하며 셰이더 개편에서 맞춘다).
- 파라미터 태그(blend time · duration · fade · 기본값 복귀 · permutation 자동 전환 등)는 파라미터마다 정하는 게임 쪽 데이터이고 셰이더 코드는 태그를 모른다. 셰이더를 만드는 사람이 기본 동작을 채워 두면 게임 코드는 값만 넘겨도 되고, 창구는 하나이며 blend time · duration 등은 같은 창구에서 덮어쓴다(사용자 결정 2027-01-01).
- 게임 쪽에서 생기는 파라미터 변경은 모두 액터(GameObject)마다 있는 파라미터 관리 체계가 쥔다(함수 하나로 모으는 것에 그치지 않고, 전역 관리자 하나에 모으지 않는다). 액터에 속하지 않는 전역 파라미터 묶음 값은 월드 쪽 하나가 쥔다. 요청 대상은 액터 전신과 특정 부위를 모두 고를 수 있다. 부위는 데이터로 이름을 정하고 메시 컴포넌트 · 머티리얼 칸 · 한 메시 안의 영역에 잇는다. 머티리얼 값 · 파라미터 묶음 · tint cache · custom data · 스프라이트 tint 를 포함한다. 체계가 진행 중인 요청을 목록으로 들고 시간(blend · duration · fade) · 겹침과 우선순위 · 유지와 복귀 · permutation 전환을 처리하며, 출처 · 대상 · 태그 단위의 취소 · 일시정지와 진행 중 목록 조회를 준다. 가만히 있는 값은 프레임 비용이 0 이다(사용자 결정 2027-01-01).
- 레이트레이싱은 일부러 뺀 기능이다. 부족한 점 조사 · 제안 목록에 넣지 않는다(사용자 결정 2027-01-01).
- 액터 파라미터 체계는 빛 · 안개 · 후처리 · 카메라 가림 · 오디오 · UI 색을 직접 쥐지 않는다(게임플레이 큐의 항목이 각자 수명을 가진다). "왼팔만" 같은 본 영역 지정은 정점 부위 버퍼로 만든다(상용 기준 기본값, 2027-01-01).
- 파라미터 태그의 이름은 `ParameterTag`(표지 머리를 쓰면 `PARAMETER_TAG_`)다. 패스 거르기 표지 `MATERIAL_TAG_*` 와 다른 것이다(사용자 결정 2027-01-01). duration 이 끝나면 기본값으로 돌아가고 태그로 "유지"를 정한다. 게임 요청은 태그를 덮고 태그가 잠근 항목만 못 덮는다. 저장 · 복제 여부는 태그에 두지 않는다(남길 상태는 컴포넌트가 가진다). 스위치의 지연 끄기는 두지 않는다(상용 기준 기본값, 2027-01-01).
- 외형 부품을 합칠지는 캐릭터마다 `CharacterAppearanceComponent` 의 `_bMergeParts` 로 고른다. 기본은 따로 그리기(부품이 메시를 공유)이고, 합치기는 오래 유지되는 차림에 켠다(사용자 결정 2026-12-31).
- 머티리얼을 묻는 게임 · 도구 코드는 배포에서도 되는 멤버를 쓴다(`isKeywordEnabled` · `isDrawnByPass` · `getShaderPath` · `getCachedShaderDefines`; `Material` · `MaterialInstance` 같은 이름). define 목록을 훑어 판정하지 않는다.
- 읽지 않은 머티리얼은 `MaterialTagIndex::loadMounted` 의 `findByKeyword` · `findByShaderPath` · `findDrawnByPass` 로 찾는다. 실행 중 켠 런타임 스위치는 색인에 없다.
- 모든 머티리얼이 읽고 자주 바뀌는 값(날씨 · 환경 시간)은 전역 값(`MaterialGlobals` → FrameCB `g_MaterialGlobal*`)으로 둔다. 파라미터 묶음 값은 `_global` 로 먹이고, 전역 값에 프로퍼티를 묶으면 오류다. 전역 값은 `shared/binding/engine_constants.h` 의 전역 머티리얼 값 목록(묶음이 먹이면 `SW_MATERIAL_COLLECTION_GLOBALS`, 씬이 모으면 `SW_MATERIAL_SCENE_GLOBALS`)에 `X( 이름 )` 한 줄로 더한다. 열거 `MaterialGlobal` · 값 칸 · 엔진 상수 · 셰이더 필드 · 프레임 시드의 쓰기와, 묶음이 먹이는 값이면 데이터가 적는 열거 `MaterialGlobalSlot` 의 열거자가 거기서 나온다.
- 퍼뮤테이션을 바꾸는 값(정적 스위치 · 키워드 칸)은 자식 머티리얼에 적거나 부모가 선언한 런타임 스위치(`bShaderFeature="0"`)를 `setKeywordEnabled` 로 켠다. `setParameter` 는 키워드 칸을 오류로 거절한다(런타임 값은 쿠킹하지 않은 조합이다).

### 화면 속도 · 왜곡

- 속도 첨부는 `SceneVelocity`(`R16G16_FLOAT`, 클리어 0). 쓰는 것은 `WritesVelocity` 패스이고 둘째 출력이다(`SW_PASS_VELOCITY` 는 포워드 · 반투명이 받는다. G버퍼는 명세의 칸이라 패스 define 만으로 쓴다 — `RenderPassTypeInfo::selectShader`). TAA · MotionBlur 는 `_listInput` 에 적는다. 외곽선 껍질은 쓰지 않는다. 읽는 패스가 없는 파이프라인(2D · 모바일 · MSAA)은 첨부도 두지 않고 Transparent 를 [색] 으로 덮는다.
- 반투명 · 입자는 [색, 속도, 반응 마스크 `SceneReactive`(`R8_UNORM`, 클리어 0)] 를 낸다(`SW_PASS_REACTIVE`). 속도는 덮임이 `_taaTranslucentVelocityOpacity` 이상인 픽셀만 덮고, 둘째 · 셋째 타깃의 블렌드는 패스가 미리 곱한 알파로 고정한다(`TranslucentHistory`). 순서 무관 반투명 합성은 반응 마스크만 낸다. TAA 는 마스크만큼 기록을 덜 믿는다.
- 하늘의 카메라 재투영은 `ScreenVelocity::isSky`(깊이 1 이고 속도 0)이다.
- `Distortion` · `DistortionApply` 는 장면 색 사본 뒤 · 반투명 앞에 둔다(뒤에 두면 앞의 반투명이 끌려 들어온다). 머티리얼은 `_alwaysDefines` 에 `MATERIAL_DISTORTION` · `MATERIAL_BLEND_TRANSLUCENT`(본보기 `engine/materials/effects/distortion.material`).

### 반투명 · 안개

- `Fog` 는 불투명 · 하늘 뒤, 반투명 · 굴절이 읽는 장면 색 사본 앞에 둔다(로드 검증). 반투명 색 패스의 안개 입력은 로드가 `Fog` 의 입력에서 물려주므로 파이프라인에 적지 않는다.
- 머티리얼 뼈대를 쓰지 않거나 장면 색 사본을 섞는 반투명 셰이더는 `SceneFog::computeSurface( 월드 위치 )` 를 표면 몫에만 덮는다(`sky/scene_fog.hlsli`, 본보기 particle · water · appearance_lit).

### 순서 무관 반투명

- 켜는 것은 파생 파이프라인(`forward_order_independent_pipeline.xml` · `deferred_pipeline_order_independent.xml`)이고, 들어가는 것은 `_alwaysDefines` 에 `MATERIAL_TAG_ORDER_INDEPENDENT` 를 적은 반투명 머티리얼이다. 다른 파이프라인에서는 정렬 반투명으로 그린다.
- `WeightedTransparent` 패스를 두면 `Transparent` 에 `_excludedMaterialDefine="MATERIAL_TAG_ORDER_INDEPENDENT"` 를 적는다(로드 검증). 합성 `Fullscreen` 패스는 바로 뒤, 정렬 반투명 앞이다. 굴절 · 왜곡 · 블렌드를 덮는 머티리얼 · 입자는 정렬 반투명에 둔다.

### 멀티샘플(MSAA)

- 켜는 것은 파생 파이프라인 `forward_multisample_pipeline.xml`(포워드, 4x)이다. TAA · 모션 블러 · 2 단계 가림의 뒤 단계가 없다. 디퍼드에는 두지 않는다(G버퍼를 샘플마다 조명해야 한다).
- 첨부에 `_sampleCount="4"`(1 아니면 4)를 적는다. 한 패스의 색 · 깊이는 샘플 수가 같다. 셰이더는 멀티샘플을 읽지 못하니 `SceneColorCopy` 패스로 형식이 같은 단일 샘플 첨부에 푼 뒤 읽는다(로드 검증).
- 멀티샘플 깊이의 이름은 `SceneDepth` 가 아니다(역할은 같다). 깊이 프리패스는 단일 샘플 `SceneDepth` 를 써서 AO · 데칼 · 접촉 그림자 · 반투명이 읽게 한다. 외곽선은 프리패스에 없으니 `MeshOutline` 뒤에 `MeshOutlineDepth` 패스를 둔다(없으면 안개 · 피사계 심도가 외곽선에서 배경의 깊이를 읽는다).

### 그림자 필터

- `gv_shadowFilter`: 0 PCF · 1 PCSS(사용자 설정) · 2 지수 · 3 분산(개발 값). 2 · 3 은 방향광만이고 `ShadowMoment` 패스 둘(가로 · 세로)이 있는 파이프라인에서만 켜진다. 점광 · 스폿 · 볼륨 안개 · 모바일은 PCF 로 읽는다. 가리개가 겹치면 빛이 번진다.
- 방향광 그림자를 읽는 패스는 `_listInput` 에 `ShadowMap` 과 `ShadowMoment` 를 함께 적는다. 역할이 달라 칸이 따로이고, 셰이더는 `ShadowMoment` 칸이 걸렸으면 그것을, 비었으면 깊이를 읽는다. "VSM" 은 가상 그림자 맵이라 분산 그림자를 줄여 쓰지 않는다.

### 실시간 반사

- `ReflectionProbeComponent::_bRealtime`(기본 끔)을 켠 프로브는 도는 동안 둘레를 다시 찍는다(`RealtimeReflectionCapture`). 찍는 뷰는 하나이고 한 번에 한 면이라, 켠 프로브가 늘면 비용이 아니라 한 바퀴가 길어진다. 구운 데이터는 첫 바퀴 전과 끈 뒤에 쓴다.
- 접기 · 거르기는 에디터 베이크와 같은 함수(`ReflectionProbeFaceSet::makeProbeData`)를 워커가 돈다. 두 길의 식을 따로 두지 않는다.
- 뷰의 HDR 그림을 게임 스레드로 되읽을 일은 `RenderViewRequest::_captureSerial` 과 `FrameViewCapture` 로 한다(번호마다 한 번 그리고 기다리지 않는다). 원본은 톤맵하는 패스의 `SourceColor` 이고 RGBA16F 나 R11G11B10F(좁은 색 판, 되읽은 뒤 RGBA16F 로 넓힌다)여야 한다(2D 파이프라인은 오류를 남기고 갱신하지 않는다).

### 컴퓨트 패스

- 원소 수에 비례해 프레임마다 도는 데이터 병렬 계산(정점 · 인스턴스 · 입자 · 격자 칸)은 컴퓨트 셰이더로 한다(사용자 결정 2026-12-31). CPU 에 남기는 것은 게임플레이 · 물리가 같은 프레임에 결과를 읽어야 하거나 화면 없는 서버가 쓰는 계산뿐이고, 그 까닭을 코드에 적는다.
- `_type="Compute"`: 컬러 출력 하나, 입력 최대 둘(깊이는 `SceneDepthCopy`), 입출력이 겹치지 않는다. 값은 `compute_pass.hlsli` 루트 상수다. GL 은 include 전에 `SW_RW_SLOT0_GL_FORMAT` 을 적는다.
- `_implementation="Compute"`(실행 종류가 `GraphicsOrCompute` 인 종류만)는 측정 이득이 있을 때만 적는다. 네이티브 bindless 백엔드만 컴퓨트로 돌고, 값은 루트 상수로 준다(컴퓨트 PSO 에 PassCB 가 없다).

### 후처리

- 뷰마다 값은 `PostProcessSettings` 한 벌. 볼륨은 **덮어쓴 칸만** 우선순위 차례로 섞고 카메라 값이 볼륨 아래다.
- 값 칸을 더할 때: `PostProcessSettings` 에 칸 하나. 볼륨의 덮어쓰기 표시(`_listOverride`)는 칸 이름이라 더할 것이 없다. 섞을 수 없는 형식은 `blendProperty` 에 줄. 기본값은 그림을 바꾸지 않는 중립. 텍스처 칸은 `DataPath`, 로드는 `PathTextureSet::requestReady`, 셰이더 쪽은 엔진 텍스처 표 이름.
- 그레이딩 · 렌즈 · 색수차 · 선명화 · 그레인은 톤맵 셰이더 안 함수, 블룸 먼지 · 고스트는 `post_bloom.hlsli` 안에 둔다. **이런 효과에 패스를 따로 두지 않는다**(왕복 하나). 값이 중립이면 C++ 가 켬 상수를 0 으로 둔다.
- 블룸은 뷰마다 끈다(`RenderViewSettings::_bBloom` — 카메라 `_renderOutput` 의 `_bBloom`, 썸네일 `EditorToolDefaults._bThumbnailBloom`). 끈 뷰는 블룸 패스와 타깃을 만들지 않는다(사용자 결정 2026-12-31: 유니티 URP 카메라별 후처리 · 언리얼 SceneCapture 표시 옵션 방식). 블룸 패스 종류를 더하면 그 줄에 `_viewCondition="Bloom"` 을, 다른 패스와 출력을 나눠 쓰면 `CullWhenUnconsumed` 도 적는다.
- 디퍼드 기본 파이프라인을 후처리 체인(`post_chain.hlsl`)으로 합치지 않는다(순서 · AO · 품질 단계가 달라 골든이 바뀐다). 합치려면 TAA · DOF · 모션 블러를 블룸 앞에 둔 새 파이프라인과 새 골든.
- 후처리 머티리얼(`_type="PostProcessMaterial"`)은 `_shaderPath` 를 적지 않고(머티리얼의 것), `_blendableLocation` 은 그 패스만 적고 자리마다 하나다. 머티리얼은 `MATERIAL_DOMAIN_POST_PROCESS`(본보기 `engine/materials/post_process/color_tint.material`).
- 후처리 출력 사슬(머티리얼 세 자리 · `Tonemap` · `Present` · `Canvas`)은 `engine/render/pipeline_bases/post_output.pipelinebase.xml` 한 곳에만 선언한다. 그림자 맵 · 대기 LUT · 구름 그림자 패스는 그것을 `_base` 로 삼는 `scene_view.pipelinebase.xml` 한 곳에 선언한다. `forward_pipeline.xml` · `deferred_pipeline.xml` 은 `scene_view` 를 `_base` 로 물려받아 제 칸만 덮고 `_after` 로 놓는다(파생은 다시 입력 · 형식만 덮는다). 톤맵 · 부호화를 바꾸는 파생은 `Present` 가 아니라 `Tonemap` 을 덮는다(`Present` 는 복사뿐이고, 톤맵 뒤에 덧그릴 것이 없는 뷰는 건너뛴다). 톤맵 뒤 첨부의 형식은 톤맵 앞 원본 색을 따른다. 게임용 파이프라인은 세 자리를 모두 그린다. 패스가 없는 자리의 블렌더블은 오류 로그를 남긴다. 패스를 두지 않는 개발 파이프라인은 `_listUnsupportedFeature` 에 `PostProcessMaterial` 을 적는다.
- 데칼(`_type="Decal"`)은 G버퍼 뒤 · 조명 · SSAO 앞, 출력은 G버퍼 알베도 · 노멀 · 머티리얼 차례. 포워드는 깊이 프리패스 판(`forward_prepass` · `forward_mobile_prepass`)에만 둔다. shortcut: 데칼마다 화면 전체, 수십 개를 넘으면 상자 래스터 · 타일 목록으로.

### 프레임 그래프

- 프레임에 한 번 모든 뷰 몫을 기록하는 일은 `_listFramePass`, 뷰마다 도는 일은 `_listPass`. 프레임 그래프가 통째로 앞이라 뷰 패스는 그 결과를 입력으로 적지 않는다. 비동기 묶음은 결과를 처음 읽는 뷰 패스 앞에서 조인하고, 선언 밖으로 읽지 않는 종류만 `OverlapsAsyncCompute`(`RenderPassTypeTable`)로 겹친다. 표시가 없는 종류는 늘 조인한다.
- `_listResource` 는 자원의 종류를 적는다(버퍼 주인은 서브시스템). `Persistent` = 프레임을 넘는 히스토리, `External` = 서브시스템이 채우는 버퍼. `Transient` 는 적지 않는다.
- 선언하지 않은 종류는 PSO 도 준비 작업도 없다. 선언한 접근의 전이는 그래프가 낸다. 패스는 한 패스 안에서 쓰고 읽어 상태가 바뀔 때만, 쓰기로 선언한 자원에 `transition` · `uavBarrier` 를 부른다.
- `_queue="AsyncCompute"` 는 컴퓨트 프레임 패스에만. `_bAsyncCompute` 가 없으면 그래픽스 큐에서 같은 차례로 돈다(비교 `-gv_asyncCompute=0`). 켜서 느려지면 원인(큐 동기화 횟수 · 조인 위치)을 고친다. 속성을 지워 끄지 않는다(사용자 결정 2026-12-23).
- 컴퓨트 큐로 가는 것은 프레임 그래프 안의 뒤 그래픽스 패스와 자원을 나누지 않는 패스뿐이다(`RenderGraph::computeQueuePlan`). 자원을 나누는 패스는 선언과 상관없이 그래픽스 큐에서 돈다(그래픽스 큐의 컴퓨트와 비동기 큐의 컴퓨트를 겹치지 않는다 — NVIDIA Vulkan dos and don'ts). 컴퓨트 큐로 간 묶음이 그래프 직후에 선언 없이 읽히는 자원(`RenderGraph::setReadsAfterGraph` — 인스턴스 · 변형 정점, 입자 라이트를 쓰는 프레임의 라이트 버퍼)에 닿으면 그 프레임은 모두 그래픽스 큐다. 실행 뒤에 따로 조인하지 않는다. 묶음이 지난 프레임에 디스패치한 스레드 수가 `-gv_asyncComputeMinThreads` 보다 적은 프레임도 그래픽스 큐다(포크 · 조인 값이 겹쳐 얻는 시간보다 크다. 0 이면 늘 컴퓨트 큐).
- 트랜지언트 앨리어싱은 적을 칸이 없다(수명은 패스 입출력 선언이 정한다). 꺼지면 원본으로 우회하는 패스의 기록 출력(TAA)만 나누지 않는다(비교 `-gv_transientAliasing=0`). 렌더 → 출력 공간을 넘기는 패스는 지터 패스뿐이다.

### 선택 스테이지 · 변위

- 지오메트리 · 헐 · 도메인은 패스 셰이더 한 파일에서만 쓴다(머티리얼 셰이더 패스 불가). 제어점 위치는 `SV_POSITION` 이 아니라 일반 값으로 넘긴다(GL 에서 오류 없이 아무것도 안 그린다). 엔진 상수 · 루트 상수를 받지 않으니 정점 스테이지에서 값으로 넘긴다.
- 머티리얼 변위는 `_alwaysDefines` 의 `MATERIAL_DISPLACEMENT` + `material_displacement.hlsli`. `_bMaterialTessellation` 이 없는 백엔드는 `DisplacementUnsupported` 오류로 남기고 평면으로 대신 그리지 않는다. 시나리오는 `<SkipUnless watch="RHI.MaterialTessellation">`.

### 고칠 때

- 렌더 상태 칸은 `Engine/Rendering/Graphics/Core/RenderState.h` 하나와 각 백엔드 읽기에 더한다. 조합 규칙은 `findInvalidReason`, 머티리얼에 내주지 않을 칸은 `applyTo`. RHI ABI 는 손으로 올리지 않는다(빌드가 스탬프를 다시 만든다).
- 그 밖의 패스 칸은 PSO(`tryMakePassPSODesc`) · 쿠커(`ShaderCookRequestCollector`) · 검증(`validate`)을 함께 고친다(실행이 읽지 않는 칸은 XML 이 거짓말을 한다). 그림이 바뀌는지는 `<ExpectImagesDiffer>` 시나리오로 확인한다.
- 패스 종류를 더할 때 고치는 곳은 패스 종류 표 `engine/render/pass_types/default.passtypes.xml`(`RenderPassTypeTable`, 엔진 기본 에셋 칸 `_passTypes`)의 줄 하나다. 있는 실행 원형으로 도는 종류는 코드를 고치지 않는다. 종류의 정체는 그 줄의 이름(XML `_type` 의 철자, 대소문자 무시)이고 열거도 코드의 사본도 없다. 종류를 가리키는 코드는 이름을 적는다(`RenderPassTypeInfo::find( "GPUCull" )` · `getEnginePSO( "GPUCull" )` — 리터럴은 컴파일 때 해시가 되고, 표에 없는 이름은 `find` 가 오류로 멈춘다). 표에 없는 파이프라인 XML 이름은 로드 오류다(`PassTypeUnknown`). 뷰에서 켜지는 조건은 줄의 `_viewCondition`(`RenderPassViewCondition` — 실행 원형은 보기 모드를 판정하지 않는다. 그릴 것이 없는 뷰에서 빠질 종류는 그 조건을 적는다 — 하늘 `Sky` · 안개 `Fog` · 렌즈 플레어 `LensFlares` · 반투명 `TransparentQueue` · 메시 외곽선 `OutlineBatches` · 주 시점만 도는 일 `MainView`. 타깃을 늘 여는 원형으로 도는 종류의 조건은 `_bDrawsOverEarlierPass` 가 내린 패스를 남긴다. 강조 방식을 적은 줄은 방식 목록이 조건이다), 실행 함수는 줄의 `_executor`(실행 원형 이름, 원형의 .cpp 가 등록부 `ViewPassExecutorRegistration` · `FramePassExecutorRegistration` 에 올린 이름)가 고른다. 줄이 이름으로 가리키는 C++ 는 그 이름을 등록한 곳이 푼다: 기본 셰이더는 `EngineDefaultAssets` 의 칸 이름(`_defaultShader`), 컴퓨트 매개변수 표는 `SW_COMPUTE_SHADER` 로 올린 형식 이름(`_computeShader`), 진단 스위치는 `RenderDiagnosticSwitch`(`_diagnosticRequest`). 없는 이름 · 빠진 칸 · 줄 사이 규칙을 어긴 줄은 표 로드 오류라 기동이 멈춘다(`RenderPassTypeTable::validate`, 대신 쓸 내장 줄이 없다). 표를 읽기 전에(정적 초기화) `find` 를 부르지 않는다. 실행기 · PSO · 파이프라인 검증에 종류마다의 `case` · 줄 · `_type ==` 비교를 더하지 않는다. 종류에 따라 갈리는 일은 줄의 칸으로 적고 코드는 질의로 읽는다: 패스가 하는 일은 깃발(`RenderPassTraitFlag` — `PostChain` · `DrawsStrandHair` · `CopiesSource` · `BindsInputsByName`), 파이프라인 XML 의 선언이 지켜야 하는 모양은 규칙(`_listRule`, `RenderPassRule` — `RenderPassTypeInfo::hasRule`)이다. 깃발 32 칸이 다 찼으므로 새 성질은 있는 칸에서 풀 수 있는지 먼저 본다(예: 톤맵 자리 = `PostChain` 이고 `OutputPass` 가 아님). 종류에만 있는 그리기 단계는 실행 원형 하나로 뗀다. 새 원형은 `Frame/Execute/<원형>PassExecutor.cpp` 하나다: 문맥(`ViewPassExecuteContext` · `FramePassExecuteContext`)을 받는 함수와 등록 줄(`const ViewPassExecutorRegistration s_…{ "이름", &함수 };`, 특수화를 쓰면 그 `static inline` 멤버)을 두고, 실행기(`FrameGraphExecutor` · `FramePassExecutor`)의 헤더 · .cpp 는 고치지 않는다(실행기에 원형의 선언도 표도 없다). 실행기의 기록 면 · 상태(private)를 쓰는 원형은 몸통을 `PassExecutorBody<파일의 열쇠 형식>` 특수화의 정적 함수로 둔다 — 실행기가 그 특수화를 벗으로 두어 전달 함수를 더하지 않는다(본보기 `GenericFullscreenPassExecutor.cpp` · `GeometryPassExecutor.cpp`). 프레임 데이터 · PSO 만 쓰는 원형은 평범한 함수다(`VFXPassExecutor.cpp`). 원형 여럿이 함께 쓰는 일만 실행기에 두고 원형 하나만 쓰는 도움 함수는 그 파일에 둔다. 있는 원형과 다른 것이 타깃 · 판정 한두 줄이면 새 원형 대신 종류의 줄에 칸을 더해 있는 원형으로 돌린다. 씬 메시를 그리기만 하는 종류는 일반 원형 `_executor="Geometry"` 로 돌린다: 타깃은 깃발(`DepthOnly` 면 깊이만, 아니면 선언한 컬러 출력 모두), 도는 뷰는 `_viewCondition` 이 정하고 원형은 보기 모드 · 씬 상태를 다시 판정하지 않는다. 컴퓨트 구현(`GraphicsOrCompute`)이 루트 상수로 받는 효과 값은 줄의 `_computeImplementationConstant`(`EngineConstant`)가, 타일 분류로 그리는 조명 패스는 줄의 엔진 자원 `DeferredTileList` 가 고른다(`RenderPipelineAsset::findDeferredTilePass`).
- 쿠커 코드를 고쳐도 번호를 올리지 않는다(쿠킹 키 = 소스 지문). 새 쿠커는 `Config/Build/CookCodeInputs.json` 에 쿠커 파일과 쿠킹본을 계산하는 알고리즘 파일 · 폴더만 적는다. 리플렉션 · 직렬화 폴더는 적지 않는다(커밋마다 지문이 바뀌어 재사용이 0 이 된다). 그쪽은 설정 해시인 직렬화 형식 스냅숏(`CookReflectionDigest`)이 맡으므로, 쿠킹본 바이트나 XML 읽기 의미를 바꾸면 그 형식의 판(`kBinFormat` · `kFormat` · `AssetTypeDesc::_formatVersion` · `kCurrentBinaryWireVersion`)을 올린다(배포 전에도 올리는 무효화 키, [CppStyle](CppStyle.md) "Constants").
- 셰이더 변형은 모두 굽고(DDC), 팩은 요청 출처(파이프라인 · 머티리얼)가 닿은 변형만 싣는다(`PackCooker::isStrippedShaderVariant`). 메시 패스 × 머티리얼 곱은 패스가 그리는 것만이다: 배치 목록(`RenderPassTypeInfo::shouldDrawBatchListOf` — 반투명 패스는 `alphaMode="Blend"` 머티리얼만, 나머지는 그 밖만)과 패스 거르기(`MaterialPassFilter`)를 런타임 PSO 변형과 쿠커가 함께 본다. 머티리얼 define 은 머티리얼 셰이더로 그리는 배치만 받는다(`RenderPassTypeInfo::mergeMaterialDefines`): 패스 자신의 셰이더로 그리는 배치(그림자 · 깊이 프리패스 · 인스턴스 강조)는 깊이 패스의 등장 디더만 받아 머티리얼이 달라도 같은 요청 · 같은 PSO 다. 패스 셰이더가 머티리얼마다 달라져야 하면 define 을 더 얹지 않고 `usesMaterialShaderForDepth` 에 조건을 더해 머티리얼 셰이더로 보낸다. 보기 모드 변형은 개발 요청(`ShaderRequestUse::Development`)에만 있다: 배포 요청은 곱하지 않고, 쿠킹본 실행(배포 · `-cooked-content`)은 셰이더를 바꾸는 보기 모드를 받지 않는다(`FrameRenderer::supportsViewMode`). 런타임이 쓰는 조합은 요청 출처에 적혀야 하고, 코드가 경로 글로 고르는 파이프라인 · 머티리얼은 `AssetReferenceFields` 표에 들어야 팩에 남는다.
- 실행에서 기록하는 PSO 번들은 두지 않는다. 머티리얼을 읽을 때 변형 PSO 를 짓고(`warmPinnedMaterialPSOs`) 드라이버 블롭(`RHIPipelineCacheFile`)이 다음 실행을 덮는다.

## 머티리얼 그래프

그래프는 `.hlsl` 과 `.gen.material` 을 생성하고 그 뒤는 손으로 쓴 머티리얼과 같다. 그래프 코드는 DevTools `Material/`(배포에 없음), 편집기는 `Panels/Asset/Material/`.

### 생성물

- 생성물(`shaders/material_graph/<줄기>_<해시>.hlsl` · `materials/…/<이름>.gen.material`)은 **커밋하고 손으로 고치지 않는다.** 그래프를 고쳤으면 `App --refresh-material-graphs -unattended` 나 편집기 저장으로 다시 쓴다(셰이더 쿠킹도 시작할 때 다시 쓴다). 낡음은 `App --check-material-graphs`(ctest `ToolCheck.materialGraphs`, 쓰지 않는다)가 잡는다.
- 엔진은 컴파일러를 모른다. 셰이더 쿠커(DevTools)가 쿠킹 전에 `MaterialGraphCooker::refreshAll` 을 직접 부르고, 엔진 · 런타임에서 그래프 코드를 include 하지 않는다.

### 파일에 적는 법

- 그래프 경로에 `/materials/` 칸이 있어야 한다(생성물 자리가 거기서 정해진다).
- 연결은 받는 노드의 `_listLink` 에 적는다. 입력 핀 하나에 링크 하나. `_listValue` 는 설정이거나 잇지 않은 핀의 상수.
- 값 · 렌더 상태(`alphaMode` · `cullMode`) 변형은 `.gen.material` 의 자식 `.material`(`_base`). 셰이더가 달라지는 변형만 그래프 `_base`(열쇠 `_name` · `_pin`).

### 새 노드 더하기

`MaterialGraphNodes.cpp` 에 한 줄만 더한다(컴파일러 · 메뉴 · 검사는 고치지 않는다).

```cpp
//                    이름     메뉴 묶음  입력                           출력                            설정
SW_MATERIAL_GRAPH_NODE( Lerp, "Math", "A:any!|B:any!|T:float=0.5", "Out:any=lerp( $A, $B, $T )", "" );
// 머티리얼 칸이 되는 노드: 마지막 인자 `HLSL 형식:프로퍼티 형식`, 설정 `Parameter` 가 칸 이름
SW_MATERIAL_GRAPH_NODE( ScalarParameter, "Parameter", "", "Out:float=%Parameter", "Parameter:string=_value|Default:float=0|Min:float=0|Max:float=1", "float:Range" );
```

| 자리 | 문법 |
|---|---|
| 입력 | `이름:형식`, 필수 `!`, 기본값 `=수치` 또는 `=HLSL 식`. `\|` 로 나눈다 |
| 출력 | `이름:형식=HLSL 식`. `$이름` 입력 · 앞선 출력, `%이름` 설정 |
| 설정 | `이름:형식=기본값`(잇지 못하는 값) |
| 형식 | `float` · `float2` · `float3` · `float4` · `any`(이어진 입력 크기, `float` 만 넓어진다) · `string`(설정만) · `asset`(설정만, 에셋 참조 — 창은 경로로 받아 `guid:` 로 적는다. 에셋을 가리키는 설정을 `string` 으로 두지 않는다) |
| 머티리얼 칸 형식 | `float` · `float4` · `uint`(텍스처 번호)만 |

- 식에는 `PixelContext` 칸(`context._uv` 등)과 `SurfaceFunction::*`(`material_functions.hlsli`) 같은 공용 함수만 쓴다. 식 안에 `|` 를 쓰지 않는다(비트 연산은 함수로 감싼 `.hlsli` 를 더한다).
- **C++ 등록은 엔진 안에만.** 쿠킹이 올리는 키트 · 게임 모듈은 대상마다 달라, 그 등록에 기대면 대상마다 결과가 갈린다(테스트 `EveryRegisteredTypeParses` · `EverySnippetExpands`). 게임 · 키트의 노드 종류는 팩 안 `*.matnodes.xml` 의 `MaterialGraphNodeTypeDef`(`_name` · `_category` · `_inputs` · `_outputs` · `_settings` 는 위 표와 같은 글, `_include` 는 식이 부르는 함수의 `.hlsli`)로 더한다. 팩 노드 선언은 등록표에 올리지 않고 쿠킹과 그래프 창이 저마다 읽은 표(`MaterialGraphNodeLibrary`)로 컴파일에 넘긴다 — 등록표가 바뀌지 않아 컴파일이 워커에서 돈다. 엔진 이름과 겹치거나 식에 `;` · `{` · `}` · `#` · 주석 · 줄바꿈이 있으면 거절된다(`MaterialGraph.PackTypeRejected`).

### 손으로 쓴 HLSL

`Custom` · `CustomFunction` 의 핀은 값 `Inputs`(입력 칸 문법, 형식은 `float` ~ `float4`만)와 `Output` 이 정하고 출력 핀은 `Out` 하나다.

- `Custom` 은 `Body` 를 `sw_custom_<번호>( PixelContext context, 입력… )` 함수 본문으로 펼친다.
- `CustomFunction` 은 `File`(`asset` 설정, 도메인 `shaders` 아래 `.hlsli`)을 생성 셰이더에 한 번 붙여 넣고 `Function( 입력… )` 을 부른다. 붙여 넣는 이유는 미리보기 생성물이 작업 도메인에 있어 상대 include 가 닿지 않아서이고, 파일 글이 내용 해시에 들어 파일만 고쳐도 다시 쿠킹된다. 그래서 붙여 넣는 파일에 `#include`(엔진 헤더는 이미 들어와 있다), 본문에 전처리 줄을 쓰지 못한다.
- 중괄호 짝 · 닫히지 않은 주석 · 겹친 입력 이름 · 설정 이름(`Inputs` · `Output` · `Body` · `File` · `Function`)과 같은 입력 이름 · HLSL 낱말 · `context` · `sw_custom_` 머리 · 다른 파일의 같은 함수 이름은 `BadCustom` · `FunctionConflict` 문제다. 견본은 `dev/engine/materials/material_graph/custom_nodes.materialgraph.xml`.

### 하위 그래프 · 층

- 하위 그래프는 `GraphInput` · `GraphOutput` 을 가진 그래프이고 `Subgraph` 노드의 `_assetPath` 로 가리킨다. 스스로를 부르면 오류.
- 층 파일의 `GraphOutput` `Name` 은 `BaseColor` · `Metallic` · `Roughness` · `Normal` · `Emissive` 가운데 하나. **층은 알파를 바꾸지 않는다**(렌더 상태라 패스가 달라진다).
- `Layer` 노드는 머티리얼 그래프에만, 노드 이름은 칸 머리(글자 · 숫자 · `_`). 상한은 `Config/Dev/DevConfig.json:_materialLayers`(`_maxLayerCount` · `_maxMaskChannelCount`).
- 층을 끄는 변형은 자식 `.material` 의 `_<층>Weight=0`(같은 셰이더). 층 파일을 바꾸거나 더하는 변형만 그래프 `_base`.

### 후처리 영역

- 출력 노드 `PostProcessOutput` 이면 후처리 머티리얼. 화면 입력 노드(`SceneColor` · `SceneDepth` · `GBuffer*`)는 후처리 그래프에만, `Layer` 는 받지 않는다(`DomainMismatch`). 컴파일은 종류 이름 · 메뉴 묶음이 아니라 등록의 영역(`MaterialGraphNodeDomain`)을 본다. 새 화면 입력 노드는 `SW_MATERIAL_GRAPH_NODE` 의 끝에 `MaterialGraphNodeDomain::PostProcess` 를 적는다.

### 오류

컴파일 문제는 `MaterialGraphIssue`(노드 이름 포함)로 돌아오고 쿠킹은 `MaterialGraph.CompileFailed` 로 실패한다(컴파일 강제). 편집기 저장은 컴파일이 통과할 때만 쓴다.

## 렌더 · RHI 결정

- **셰이더 라이브 컴파일은 사용자가 시도할 때만**(사용자 결정, 여러 차례 지시. 2026-12-27 기록): 에디터에서 셰이더 · 머티리얼을 고쳐 다시 읽기, 명시한 굽기 명령만 컴파일한다. 시나리오 · 테스트 · 검증 · 게임 실행은 미리 구운 것만 쓰고, 캐시에 없으면 컴파일하지 않고 오류로 멈춘다(언리얼 쿠킹 빌드). 컴파일 자체를 보는 검사(핫 리로드 · `shader-syntax-check`)만 그 검사가 선언해 컴파일한다. 강제: 컴파일하는 함수는 모두 증표 `ShaderCompileKey` 를 받고, 캐시 미스는 `ShaderCacheSubsystem.ShaderNotBaked` 오류다. 시나리오의 선언은 루트 `compilesShaders="true"` 다. 개발 실행의 변형은 `App --cook-shaders -cook-development-shaders` 가 콘텐츠에서 열거해 모든 검증 백엔드로 굽는다(배포 쿠킹과 같은 열거 `ShaderCookRequestCollector::collectAllRequests`, 검증은 시작에 한 번 돌린다). 시나리오가 `ShaderNotBaked` 로 지면 요청 기록이 아니라 그 열거를 고친다. 열거가 뺀 축(엔진 기본 머티리얼이 아닌 것의 보기 모드, 기본 셰이더가 아닌 머티리얼의 메시지 변형)은 실행이 `build/Cache/ShaderRequests` 에 적고 `-shader-request-dir=<폴더>` 가 굽는다(에디터에서는 Ctrl+F8).
- **C++ · 셰이더 공유 선언(사용자 결정 2027-01-01, 전환 중):** 언리얼 `Engine/Shaders/Shared` 처럼 전용 폴더의 `.h` 만 함께 include 한다. 담는 것은 GPU 구조체 · 양쪽에서 쓰는 상수와 플래그 · C++ 가 쓰는 상한 · 두 언어가 같은 글인 pack · 플래그 함수다. 계산 식은 C++ 와 셰이더가 둘 다 실행 중에 돌리는 것만 두고(식을 두 벌로 적지 않는다) 그 밖의 식 · 셰이더 코드는 두지 않으며, C++ 가 `.hlsl` · `.hlsli` 를 include 하면 린트 실패다. 아래 줄은 지금 상태다(식 `.hlsli` 를 C++ 로 옮기는 일이 남았다).
- **C++ · 셰이더 공유 헤더:** 양쪽이 컴파일하는 글은 `Content/engine/resource/shaders/shared/` 에 두고 `"shared/…"` 로 include 한다. 구조체 · 상수 · 번호 · 비트 담기와 풀기는 선언 헤더 `.h`(언리얼 `/Engine/Shared/*Definitions.h` 자리), 계산 식은 `.hlsli` 다. 비트로 묶은 값은 `.h` 의 `…Packing` 구조체 하나가 담고 풀며, 시프트 · 마스크를 C++ 와 HLSL 에 따로 적지 않는다. C++ 는 그 밖의 `.hlsli` 를 include 하지 않고, shared 는 shared 만 include 하며, C++ 헤더(`ShaderInterop.h`)를 include 하는 셰이더는 `shared/common/shader_shared.h` 하나다. GPU 전용 코드(리소스 · `common.hlsli` 의존)는 shared 밖에 둔다. 강제: 린트 `shaders`.
- **G버퍼:** 속성을 추가하면 남는 채널 · 정밀도를 검사한 뒤 `SW_GBUFFER_LAYOUT_VERSION` 을 올린다. 겹친 엽(박막 · 털 · 스타킹 · 비단)은 포워드 전용(`MATERIAL_FORWARD_ONLY`)이다. 칸을 늘리면 모든 디퍼드 픽셀이 대역폭을 치른다. 모바일 · 웹은 측정 전까지 포워드. 포워드 · 디퍼드 비교는 같은 장면 · 해상도 · 플랫폼에서 GPU 시간 · G버퍼 대역폭 · PSO 수 · 라이트 수로.
- **메시:** 모든 메시는 인덱스를 가진다(색인 없는 이중 모드 금지). 스킨 결과는 칸(`AnimationSkinAllocation`)마다 두고 메시 사본을 만들지 않으며, 프레임마다 바뀌는 번호(팔레트 순서)를 인스턴스에 싣지 않는다. 변형이 필요한데 칸이 무효인 인스턴스는 그리지 않는다(레스트 포즈로 대신하지 않는다). GPU 인스턴스 LOD 와 CPU 선택은 한 규칙(`MeshLODSubsystem::isGPUSelectable`).
- **구조 버퍼 범위:** 원소 수 상수(`g_Sw<Name>Count`)와 함께 넘기고 읽기 함수 한 곳에서 범위 밖이면 0 을 돌려준다(`if` 로, 삼항은 양쪽을 평가한다). 셰이더 `GetDimensions` 로 원소 수를 읽지 않는다(GLSL 변환 · DX12 루트 SRV 에서 뜻이 갈린다).
- **선택 스테이지:** 스트림 아웃은 RHI 에 더하지 않는다. 지오메트리 · 테셀레이션은 `RHICapabilities` 가 참인 곳만, WebGPU 대체와 함께. 지형 · 풀 전용 경로는 테셀레이션보다 compute 배치 + 간접.
- **RHI 형식 지원:** 형식 · 용도 조합은 실제 자원 · 렌더 상태로 질의하고, 미지원 경로는 백엔드별 시나리오로 본다.
- **bindless:** 힙 · 세트 하나 제자리 덮어쓰기, 갱신마다 힙 전체 복사, 셰이더 간접 표, 스파스 텍스처, 텍스처별 세대는 하지 않는다(`rebindBindlessTexture` · `RHIDescriptorRingMirror` 를 쓴다).
- **텍스처 스트리밍:** 밉 범위 읽기(`TextureMipLayout` · `readAsync` 의 `ByteRange` · `_maxBytesInFlight`)를 쓴다. 파일 꼬리 · 벌크 분리, KTX2, 메모리 맵은 하지 않는다.
- **자동 렌더 배율:** GPU 타임스탬프(`GPUFrameTimer`)로만 잰다(벽시계 · CPU `RT.Frame` 금지). 타임스탬프 없는 장치는 오류 한 번 뒤 끈다.
- **입자 정렬:** 뜻 없는 조합(더하기 블렌드 · 띠 · 불투명 메시 + 정렬)과 정렬하는 방출기의 `_maxParticles` > 512 는 로드 오류다(조용히 건너뛰지 않는다).
- **입자 시뮬레이션:** GPU 하나다(충돌은 `SceneDepth` · `RainOcclusion`). 게임 규칙이 입자를 읽지 않으므로 CPU 시뮬레이션 · 물리 광선 충돌을 다시 두지 않는다. 개발 도구가 입자를 볼 때는 되읽는다(감시 값 `VFX.ParticlesInBox`).
- **업로드 · 스레드:** 전용 업로드 스레드는 넣지 않는다(대기를 없애려면 "보이는 메시는 그 프레임에 있다" 계약부터 바꾼다). 기록 경로의 잎 락(DX12 `OnlineBlockPool` 의 잠금 · `_commandListPoolMutex`)은 두고 줄무늬 락은 쓰지 않는다. 병렬 구간 임시 멈춤은 넣지 않는다.
- **업로드 방식은 엔진이 고른다:** 부르는 쪽은 바뀐 칸을 표시하거나 채우는 함수만 넘긴다(사용자 결정 2026-12-23). 부분 · 가까운 구간 합침 · 전체, 매핑한 업로드 메모리에 바로 쓰기 · 임시 배열 경유는 업로드 형식 안에서 정하고 호출처에 분기를 두지 않는다. 사이 칸을 함께 올리는 합침은 원본이 버퍼 전체의 최신 사본이고, GPU 가 그 칸을 고쳐 쓰지 않거나 업로드 뒤 매 프레임 독립한 기준값에서 다시 쓸 때만 한다.
- **확장:** 기본 씬 수집과 `RenderExtensionRegistrySubsystem` 은 합치지 않는다(같은 기능을 두 번 구현하는 사례가 나올 때만 공통 기여 API). `IEngineRenderer` 경계 · 프로브 revision 캐시 · 머티리얼 변경 감지는 유지한다.
- **표시 플래그:** 렌더 기능을 항목별로 끄는 디버깅 토글은 Dev 에 두고, 셰이더 쪽은 개발 셰이더에서만 다뤄 Shipping 에 들지 않게 한다(사용자 결정 2027-01-01).
- **디버그:** 새 보기 모드(가림 · 스트리밍)는 만들지 않는다(창 · HUD 에 있다). 손 포인터 병렬 본문(셰이더 쿠킹 사슬 · GPUSceneBuilder 트랜스폼 복사 · `ConformModifier` 정합)은 형식으로 담을 수 없어 둔다.
