**ScreenCapture** 一个小巧但功能强大的Windows截图工具。

![banner](./Doc/banner.png)

## 特性

- 截图、绘图标注、钉图（支持鼠标滚轮放大缩小）。
- 取景框（拾色器），支持快捷键复制 RGB 颜色（`Ctrl+R`）、 HEX 颜色（`Ctrl+H`）与 CMYK 颜色（`Ctrl+K`）。
- 绘制椭圆、正圆（按住`Shift`）、矩形、正方形（按住`Shift`）、箭头、标号等。
- 绘制曲线、直线（按住`Shift`）、马赛克、橡皮擦、文本等。
- 可以随时修改、删除已绘制的元素（鼠标移到元素上）。
- 撤销（`Ctrl+Z`）、重做（`Ctrl+Y`）、保存为文件（`Ctrl+S`）、保存到剪贴板（`Ctrl+C`或双击）。
- 运行速度快（纯原生，有硬件加速）、内存占用低（~50MB）。
- 体积小（~800KB）、仅一个可执行文件，无需安装，不依赖任何动态链接库。
- 支持多种命令行参数直接启动指定的功能。

## 下载

[Release](https://gitcode.com/liulun1/ScreenCapture/releases) （~800KB）

>以下两个项目也是本人开发得，都有小巧、高速、低耗得特性
> 
>  - [LongCapture](https://github.com/xland/LongCapture) 长截图工具。
>  - [ScreenRecorder](https://github.com/xland/ScreenRecorder) 录屏工具。

## 限制

- 最低支持 Windows 10 1703（build 15063），x64，不兼容Mac、Linux
- 无托盘图标，用完即走，不会驻留再系统中，如需快捷键启动截图，可以考虑使用 [AutoHotKey](https://www.autohotkey.com/)



## 命令控制

所有命令行参数都是**可选的**，无参数启动时将显示完整的截图界面。

### --path

设置本次截图的文件保存路径

```powershell
//如果路径是目录，则保存文件时会自动生成文件名
ScreenCapture.exe --path:"D:\\doc"

//如果路径包含文件名，则按此文件名保存文件（文件存在则覆盖）
ScreenCapture.exe --path:"D:\\doc\\test.png"
```

### --cap

设置截图区域（与 --pin 互斥）

区域截图：

```powershell
//截取指定区域：x,y为左上角坐标，width,height为宽高
//保存到剪贴板（clipboard参数可选，不指定时保存到文件）
ScreenCapture.exe --cap:area,10,10,500,600,clipboard

//保存到指定路径
ScreenCapture.exe --cap:area,10,10,500,600 --path:"D:\\doc"
```

全屏截图：

```powershell
//截取整个屏幕并保存到剪贴板（clipboard参数可选，不指定时保存到文件）
ScreenCapture.exe --cap:fullscreen,clipboard

//截取整个屏幕并保存到指定路径
ScreenCapture.exe --cap:fullscreen --path:"D:\\doc"
```

自定义截图：

```powershell
//用户拖拽鼠标确定截图区域后保存到剪贴板（clipboard参数可选，不指定时保存到文件）
ScreenCapture.exe --cap:custom,clipboard

//用户拖拽鼠标确定截图区域后保存到指定路径
ScreenCapture.exe --cap:custom --path:"D:\\doc"
```

### --pin

设置钉图窗口（与--cap 互斥）

钉住剪切板图像：

```powershell
//钉住剪贴板内的图像，x,y为钉图窗口坐标（可选）
//如果省略坐标，默认坐标为100,100
ScreenCapture.exe --pin:clipboard,100,100
ScreenCapture.exe --pin:clipboard
```

钉住文件图像：

```powershell
//钉住指定的图像文件，x,y为钉图窗口坐标（可选）
//如果省略坐标，默认坐标为100,100
ScreenCapture.exe --pin:file,"D:\\test.png",100,100
ScreenCapture.exe --pin:file,"D:\\test.png"
```

钉住屏幕指定区域的图像：

```powershell
//钉住桌面某个区域的图像
//格式：--pin:area,x,y,width,height,windowX,windowY
//前四个参数为截取区域，后两个为钉图窗口坐标（可选）
//如果省略窗口坐标，默认坐标为100,100
ScreenCapture.exe --pin:area,100,100,500,600,800,10
ScreenCapture.exe --pin:area,100,100,500,600
```

### 示例

```powershell
//无参数启动，显示完整截图界面
ScreenCapture.exe

//快速截图到剪贴板
ScreenCapture.exe --cap:custom,clipboard

//高质量截图保存
ScreenCapture.exe --cap:area,0,0,1920,1080 --path:"D:\\screenshot.png"

```


## 集成

示例为 Node.js 或 Electron，Python类似。

```js
let spawn = require("child_process").spawn;
let child = spawn("./path/to/ScreenCapture.exe");
child.on("close", (code) => {
    /// 退出代码说明：
    /// 0: 未定义
    /// 1: 点击关闭按钮退出
    /// 2: 点击鼠标右键退出
    /// 3: 按ESC键退出
    /// 4: 复制RGB颜色时退出
    /// 5: 复制HEX颜色时退出
    /// 6: 复制CMYK颜色时退出
    /// 7: 复制鼠标位置时退出
    /// 8: 保存到文件时退出
    /// 9: 保存到剪贴板时退出
    console.log("退出代码:", code);
});
```

## 编译

- main分支依赖 [DUI](https://github.com/xland/DUI) GUI 框架.
- 使用 Visual Studio 2026（With C++ Desktop Dev Kit）即可编译项目。
- [2.5.15（基于 CompositionUI）](https://github.com/xland/ScreenCapture/tree/compositionUI)
- [2.4.25（基于 D2D）](https://github.com/xland/ScreenCapture/tree/2.4.25)
- [2.3.3（基于 Qt）](https://github.com/xland/ScreenCapture/tree/2.3.3_qt)。

## 赞助

<table>
  <tr>
    <td align="center">
      <img alt="支付宝赞助" src="./Doc/alipay.jpg" width="160" height="160">
      <p>支付宝赞助</p>
    </td>
    <td align="center">
      <img alt="微信赞助" src="./Doc/wechat.png" width="160" height="160">
      <p>微信赞助</p>
    </td>
    <td align="center">
      <img alt="作者微信" src="./Doc/author.jpg" width="160" height="160">
      <p>作者微信</p>
    </td>
    <td align="center">
      <img alt="公众号二维码" src="./Doc/gongzhonghao.jpg" width="160" height="160">
      <p>公众号：桌面软件</p>
    </td>
  </tr>
</table>