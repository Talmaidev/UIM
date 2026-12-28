#ifndef UIM_PROJECT_H
#define UIM_PROJECT_H

/* Editor project (.uireproj) serialization and package build.
 *
 * The file is a complete document snapshot: every page, every node, node
 * layout/geometry/flags/action, component config bytes, and attached
 * component instances. Stable keys are the identity used to rebuild parent
 * links; node ids are deliberately not persisted.
 *
 * Asset files are kept outside the project file:
 *   <project-root>/.uirassets      asset registry
 *   <project-root>/<relative>      asset payloads
 * This keeps the format readable and lets the package builder copy the same
 * relative paths into dist/<project>/ so registry entries stay valid.
 */

#include "uim_asset_registry.h"
#include "uim_component_manager.h"
#include "uim_layout_document.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIR_PROJECT_VERSION 3u
#define UIR_PROJECT_VERSION_MIN 1u
#define UIR_PROJECT_PATH_CAP 600u
#define UIR_PROJECT_NAME_CAP 128u

/* Serialize/deserialize a complete document without touching the filesystem.
 * These back both Save and the editor's structural undo snapshots.
 * `project_name` may be empty for an in-memory snapshot. */
uim_Result uir_project_serialize(const UIM_ComponentManager *manager,
                                 const uim_PageId *pages,
                                 size_t page_count,
                                 const char *project_name,
                                 unsigned char **out_data,
                                 size_t *out_size);

uim_Result uir_project_deserialize(const unsigned char *data,
                                   size_t size,
                                   UIM_ComponentManager **out_manager,
                                   uim_PageId *out_page,
                                   uim_NodeId *out_root,
                                   char *out_name, size_t name_cap);

/* Save the selected pages. `pages[0]` is the entry page written into the
 * manifest. Every node in each page must have a stable key. Version 2 stores
 * component-instance property values, registered properties and node bindings;
 * version 1 files remain loadable. */
uim_Result uir_project_save(const UIM_ComponentManager *manager,
                            const uim_PageId *pages,
                            size_t page_count,
                            const char *path);

/* Load a .uireproj into a newly created manager. On success the caller owns
 * *out_manager and must destroy it. *out_page and *out_root address the entry
 * page and its first root node. out_root_path receives the project directory. */
uim_Result uir_project_load(const char *path,
                            UIM_ComponentManager **out_manager,
                            uim_PageId *out_page,
                            uim_NodeId *out_root,
                            char *out_root_path, size_t root_cap,
                            char *out_name, size_t name_cap);

/* ---- Unified document + layout load/save / 文档与布局统一加载保存 ---------- */

/* Load a complete document once: the component manager and the authoritative
 * layout document are produced together from one UIRJ file. The layout section
 * is parsed and validated; legacy files without a section migrate in memory
 * with layout_revision 0.
 * 一次打开文档：同时得到 manager 与权威布局文档；布局节参与解析与校验；
 * 无布局节的旧档内存迁移，revision 0，不写回原文件。
 *
 * Ownership / 所有权: on success the caller owns *out_manager (destroy with
 * uim_component_manager_destroy) and *out_layout_doc (destroy with
 * uim_layout_document_destroy). Pass out_layout_doc=NULL to parse but discard
 * the layout section; the body manager still owns the document body.
 * 成功后调用方拥有 manager 与 layout doc，需分别释放；传 NULL 表示解析后丢弃布局节。
 *
 * `callbacks` may be NULL; diagnostics go into `diags`/`diag_cap` with
 * `*out_diag_count` and the aggregated report in `report` (both optional).
 * 回调可空；诊断写入调用方缓冲，报告可选。 */
uim_Result uir_project_load_ex(const char *path,
                              UIM_ComponentManager **out_manager,
                              uim_PageId *out_page,
                              uim_NodeId *out_root,
                              char *out_root_path, size_t root_cap,
                              char *out_name, size_t name_cap,
                              uim_LayoutDocument **out_layout_doc,
                              const uim_LayoutCallbacks *callbacks,
                              uim_LayoutDiag *diags, size_t diag_cap,
                              size_t *out_diag_count, uim_LayoutReport *report);

/* In-memory variant of the unified load. 内存版统一加载（不触达文件系统）。 */
uim_Result uir_project_deserialize_ex(const unsigned char *data, size_t size,
                                     UIM_ComponentManager **out_manager,
                                     uim_PageId *out_page,
                                     uim_NodeId *out_root,
                                     char *out_name, size_t name_cap,
                                     uim_LayoutDocument **out_layout_doc,
                                     const uim_LayoutCallbacks *callbacks,
                                     uim_LayoutDiag *diags, size_t diag_cap,
                                     size_t *out_diag_count, uim_LayoutReport *report);

/* In-memory variant of the unified save: body serialization plus the layout
 * section. `layout_doc` may be NULL (section omitted). Unknown body lines
 * retained from the previous load are appended verbatim; unknown layout
 * lines ride inside the layout document.
 * 内存版统一保存：主体序列化 + 布局节；layout_doc 可空；保留的未知行原样写回。 */
uim_Result uir_project_serialize_ex(const UIM_ComponentManager *manager,
                                    const uim_PageId *pages,
                                    size_t page_count,
                                    const char *project_name,
                                    const uim_LayoutDocument *layout_doc,
                                    unsigned char **out_data,
                                    size_t *out_size);

/* Unified write-time transaction: validate layout -> serialize body+section ->
 * temp file -> backup (.bak) -> atomic replace -> migration journal. A FAILED
 * validation leaves the original file untouched. 统一写盘事务：校验 → 序列化
 * 主体+布局节 → 临时文件 → .bak 备份 → 原子替换 → 迁移日志；FAILED 不覆盖原文件。 */
uim_Result uir_project_save_ex(const UIM_ComponentManager *manager,
                               const uim_PageId *pages,
                               size_t page_count,
                               const char *path,
                               const uim_LayoutDocument *layout_doc,
                               const uim_LayoutCallbacks *callbacks,
                               uim_LayoutDiag *diags, size_t diag_cap,
                               size_t *out_diag_count, uim_LayoutReport *report);

/* Unified single-file `.uiproj` container save: validates the layout (a FAILED
 * document leaves the original file untouched), assembles the ZCSRPROJ 1
 * container (project section via serialize_ex + the caller-supplied opaque
 * scene bytes), then writes through the same temp -> .bak -> atomic replace ->
 * migration journal transaction as save_ex.
 * 统一单文件容器保存：先校验布局（FAILED 不动原文件），组装 ZCSRPROJ 1 容器
 * （project 段经 serialize_ex + 调用方提供的不透明 scene 段），再走与 save_ex
 * 相同的临时文件 → .bak → 原子替换 → 迁移日志事务。scene_bytes 可为 NULL、
 * scene_size 为 0。 */
uim_Result uir_project_save_container_ex(const UIM_ComponentManager *manager,
                                          const uim_PageId *pages,
                                          size_t page_count,
                                          const char *path,
                                          const uim_LayoutDocument *layout_doc,
                                          const unsigned char *scene_bytes,
                                          size_t scene_size,
                                          const uim_LayoutCallbacks *callbacks,
                                          uim_LayoutDiag *diags, size_t diag_cap,
                                          size_t *out_diag_count, uim_LayoutReport *report);


/* Read the opaque scene section from a single-file `.uiproj` container.
 * UIM does not parse or reinterpret scene bytes; the runtime hands them to
 * zcsr_scene_io. Returns uim_ERR_NOT_FOUND for a legacy project file and
 * uim_ERR_RANGE for a malformed container. */
uim_Result uir_project_read_scene_bytes(const char *path,
                                        unsigned char **out_data,
                                        size_t *out_size);

/* Build dist/<project>/ with:
 *   player.exe
 *   project.uireproj
 *   .uirassets (when present)
 *   assets/<relative-path> for every registered asset
 *   manifest.txt
 * output_root may be NULL, in which case project_root is used. */
uim_Result uir_project_build_package(const char *project_path,
                                     const char *editor_exe,
                                     const char *output_root,
                                     const char *project_root,
                                     const uir_AssetRegistry *assets,
                                     char *out_package, size_t package_cap,
                                     char *out_project, size_t project_cap,
                                     char *out_player, size_t player_cap);

#ifdef __cplusplus
}
#endif

#endif /* UIM_PROJECT_H */
