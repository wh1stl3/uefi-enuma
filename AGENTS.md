# Agent instructions — uefi-enuma

## 治理规则（必读）
1. 长期规则：`../../docs/context-brief.md`（目标/卡点策略/硬边界/验证标签）；决策 `../../docs/decisions.md`；环境 `../../docs/env.md`。
2. AI 分工：`../../docs/routing.md`。
3. enuma 目标与路线：`../UniXNU-enuma/AGENTS.md`、`../UniXNU-enuma/README.md`（iPadOS 17.7.11 / 21H461 / iPad7,1，SM8250-AC）。

## 职责
维护 enuma（SM8250-AC，骁龙 870）的 Mu-Silicium UEFI 集成：内存保留、平台初始化、固件打包、硬件交接。
本仓派生自 UniXNU/uefi-sheng@66421cb（2026-11-06）；sheng 板级值为跨 SoC 参考，仅可借鉴实现结构，禁止照抄（MMIO/IRQ/面板/电源须 enuma 证据）。

## enumaPkg 现状（2026-11-10）
`Platforms/Xiaomi/enumaPkg/` 由同 SoC 的 `pipaPkg`（Xiaomi Pad 6，SM8250-AC）派生：KonaPkg 基座、`SOC_TYPE = 2`、SMBIOS/面板已换成 Pad 5 Pro 5G 的公开规格。
已可构建，既有实机已到 SEC→DXE→UniXNU→DarwinBoot 交接（设备仓 README:17–23、porting.toml firmware/memory 证据）：
- `[uefi_fd] base/size` 为 0x9FC00000/0x300000，已与 enuma XBL uefiplat.cfg 对齐；MemoryMapLib 的 23 行 DDR 表亦已按该 cfg 对齐，DXE Heap 已合并修复分配失败。
- 厂商 `Binaries/enuma/` 的 52 模块及板级 DTB 已接入本地 ignored 输入，不入库；DTB 被 ABL 接受不等于内容已完整核验。
- SimpleFbDxe 复用 ABL 显示，厂商 DisplayDxe 挂起仍未解决；保留区/动态内存所有权、ACPI 与完整硬件支持不能由上述启动事实推定完成。继续修改前核对源码剩余 TODO 与设备记录，不复用 pipa 板值。

## 必读（官方文档）
1. README.md、Building.md、`Platforms/Xiaomi/shengPkg/PORTING.md`（作为 enumaPkg 结构参考）。
2. [firmware integration](https://unixnu.com/zh/porting/uefi-firmware)、[SoC support](https://unixnu.com/zh/porting/soc-support)、[porting](https://unixnu.com/zh/porting/)、[repository specification](https://unixnu.com/zh/porting/device-repository)、[component catalog](https://unixnu.com/zh/reference/components)、[device-tree specification](https://unixnu.com/zh/porting/device-tree)、[bring-up](https://unixnu.com/zh/porting/bring-up)。
3. 所选组件的 README、构建接口与实现；[payload](https://unixnu.com/zh/concepts/payload)、[building](https://unixnu.com/zh/building)。

## 硬边界
- 禁止提交 OEM 二进制、设备标识符、生成镜像；vendor 输入放 `.cache/firmware/` 不入库（见 context-brief 硬约束）。
- 内存大小/基址修改与 `*_verified=true` 须用户当轮确认。
- DSC/FDF 必须含 `UniXNUPkg/Application/UniXNU`、`UniXNUPkg/Driver/UniXNUDxe`、`DarwinBootPkg/Driver/DarwinBoot`；用 FDT initrd 负载时再加 `UniXNURamDiskDxe` + `DiskIoDxe` + FAT。
- 提交格式 `[uefi-enuma][<area>]` + Change/Evidence/Risk；不 force push（main 已设保护）。
