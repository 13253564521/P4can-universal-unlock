# ESP32-P4-NANO 16 MB 监听版

本目标适用于微雪 ESP32-P4-NANO，已测试芯片版本为 v3.1。三个 TWAI 控制器固定为硬件只听，TX 引脚未分配。上电即统计接收帧、总线错误和 FIFO 溢出。开启串口采集后，沿用原工程的 USB Logger v2 协议、512 帧缓冲区和 `@CAN` 记录格式。

第一次接线时，请看[三路 CAN 接线图与实物对照](WIRING.zh-CN.md)。每路各有一张图，标明 USB-C 朝向、排针位置和模块的四个针脚。

| 物理通道 | 接收 GPIO | 速率 |
| --- | --- | --- |
| CAN 1 | 21 | 500 kbit/s |
| CAN 2 | 23 | 500 kbit/s |
| CAN 3 | 27 | 500 kbit/s |

使用 Type-C 的 CH343 串口，115200 baud、8N1。外部 CAN 信号需经 3.3 V 兼容收发器的 RXD 接入。只接 USB 时，接收帧计数应保持为零。

## 构建

在 ESP-IDF 5.5.3 环境中，从本目录运行以下命令。目标芯片、16 MB Flash、PSRAM 和 UART0 由项目配置指定。首次构建会下载锁定的组件版本。

```sh
idf.py build
```

从仓库根目录运行 `./Compile-P4-Variants.ps1 -CheckFlashPort COM3 -NanoListen` 可以单独核对容量。需要写入开发板时，在本目录运行 `idf.py -p COM3 flash`。这会替换引导程序、分区表和应用。原机镜像备份请保存在仓库外。

## 诊断

发送以换行结尾的 ASCII 命令。

| 命令 | 响应 |
| --- | --- |
| `LOGGER HELLO` | `@HELLO,2,<version>` |
| `LOGGER START PASSIVE` | `@START`、基线 `@CTRL`，随后输出 `@CAN` 和每秒统计 |
| `LOGGER STATUS` | `@CTRL` 和 `@STAT`，包含会话、已观察、已入队、已丢弃、待输出数 |
| `LOGGER STOP` | 停止接收新记录，输出队列排空后的 `@CTRL` 与 `@STOP` |
| `LOGGER DIAG` | 每路一行 `@DIAG,bus,rxGPIO,LISTEN_ONLY,received,state,TEC,REC,busErrors,missed,overruns` |
| `LOGGER WEB` | 热点状态，就绪后返回 SSID 和 IP |

控制器状态 0、1、2、3 分别代表正常、警告、错误被动和总线关闭。`LOGGER START ACTIVE` 返回 `@ERROR,listen_only`。CH343 串口无法感知串口终端关闭，请用 `LOGGER STOP` 结束采集。

手机可连接 `P4-CAN-XXXX` 热点，默认密码为 `12345678`，在浏览器打开 `http://192.168.4.1/`。网页显示三路总线状态、错误计数及最近一帧。`GET /api/system/stats` 返回同一组诊断数据。原工程的车辆控制、主动采集模式和固件上传入口均未编入此目标。
