# View 初始配置的唯一来源

ChannelPage 对应的初值头文件：src/views/ChannelPageDefaults.h。
MainWindow 对应的初值头文件：src/views/MainWindowDefaults.h。

ChannelSettings 继承 ChannelPageInitialValues，不再复制字段初值；创建通道时，ViewModel 接收 ChannelSettings，Model 将同一值传给 worker，View 从 ViewModel 的 settings 加载全部控件。下载设置保存后经过同一配置对象传入 worker，已连接的通道无需重新初始化即可修改任务选项。

| 修改内容 | 位置 |
|---|---|
| CAN / LIN 名称、波特率、ID / NAD、在线或模拟初始模式 | ChannelPageInitialValues 普通成员及 linName / linProfile / linBitrate / defaultSimulation |
| P2、P2*、保活使能及周期、编程 / 安全级别 | ChannelPageInitialValues 普通成员 |
| 镜像路径、BIN 基址、Driver 使能、重复下载参数 | ChannelPageInitialValues 普通成员 |
| App 初始流程、反馈框、RID / DID、连续帧字节上限、复位等待、27 DLL 路径、默认 seed-as-key | initialDownloadProfile() |
| CAN 网络层选项 | canNetwork |
| 报文跟随、文本缓存数、耗时刷新周期 | followFrames / logCapacity / elapsedRefreshMs |
| 主窗口尺寸、字体、标题、版本和默认配置文件路径 | MainWindowInitialValues |

新建通道使用标准 CAN 500 kbit/s、诊断 ID `715/795`，或 LIN 19200 bit/s、NAD `5F`、10 ms 诊断时隙。下载可独立设置 CAN 发送和接收 ID。下载初值的复位等待为 1500 ms，复位、复位后的扩展会话和身份读取默认检查负响应及超时。

读取旧版通道配置时，内置在线配置中可识别的旧初值会迁移。导入的模拟配置及已定制的 ID、下载 ID、判定表或非默认复位等待继续以保存值为准。配置保存后可重新指定通道参数。

协议库的 FlashProfile / CanOptions / SessionOptions 保留独立协议层默认值，供非 UI 调用及历史协议测试使用；实际页面运行时由 ChannelSettings 提供参数。协议层不依赖 QWidget，默认配置头只包含 Qt Core 类型与步骤元数据。

构建使用 qt6 / qt5 预设。Windows 图标在 resources/app.rc 中引用根目录 SimpleCN.ico，同时 Qt 窗口通过 qrc 使用同一文件。

## 正式产品兼容配置

`product-compatibility.json` 随包放在 `SimpleCN.exe` 同级目录。正式配置与 ROM 标记解码器使用相同的构建来源。通道设置、历史配置、测试模式和文件自身的标签均不提供备用产品值。

```json
{
  "projectKeyword": "32144TST",
  "hardwareCode": "A"
}
```

`projectKeyword` 对应标签的前八个 ASCII 字节。`hardwareCode` 对应标签版本字段的第一个字节。长硬件展示版本无需填写。

下载预检在发送前完成，正文 CRC、配置 CRC、项目号、硬件版本和里程碑版本按实际结果汇总。App 或 Boot 自动解析失败时，确认后可以按所选类型和地址发送单包。无法读取文件或无法形成可发送数据时停止。确认仅用于本次下载及其相同文件内容的重复轮次，取消时不发送。文件原字节及 ECU 校验保持原样。
