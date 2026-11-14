# 日已记日（YesterFold）

一个本地运行的加密日记本。  
适合记录日常、按日期回看，以及保存一个私人的计数器历史，支持导入导出日记。

## 特点

- 本地保存：日记数据默认写入 `data/diary.enc`，不依赖云端或账号。
- 加密存储：使用 `Argon2id` 从密码派生密钥，并用 `XChaCha20-Poly1305` 加密与校验数据。
- 防篡改：密码错误、文件损坏或密文被修改时，解密会失败。
- 自动保存：写入、编辑、导入、改密码、计数器变更后都会立即保存。
- 轻量：单个 `YesterFold.exe` 体积不到 4 MB，运行时内存通常约 0.7 MB 到 1 MB。

<img src="docs/images/low-memory.png" alt="低内存占用截图" width="720">

-好吧因为是终端应用，实际要算上终端的内存占用，大概是30mb（

<img src="docs/images/high-memory.png" alt="完整内存占用截图" width="720">


## 界面预览

### 主界面

<img src="docs/images/main.png" alt="主界面" width="720">

### 写入今日

<img src="docs/images/edit.png" alt="写入今日界面" width="720">

### 按日期编辑

<img src="docs/images/day-edit01.png" alt="按日期选择界面" width="720">

<img src="docs/images/day-edit02.png" alt="按日期编辑界面" width="720">

### 查看全部日记

<img src="docs/images/watch.png" alt="查看全部日记界面" width="720">

### 全部日记内关键词搜索

<img src="docs/images/search.png" alt="搜索日记演示" width="720">

### 导入导出

<img src="docs/images/in-out.png" alt="导入导出界面" width="720">

### 神秘计数器

<img src="docs/images/counter.png" alt="神秘计数器界面" width="720">


## 使用

下载完.exe直接运行：

```bat
YesterFold.exe
```

如果下载的是YesterFold-ShaderEdition版本，则先运行：
```bat
Install-Terminal-Profile.bat
```
这一步会帮你自动配置好预制好的好看的终端美化包。
然后再运行：
```bat
YesterFold.exe
```

首次启动会要求设置日记密码，之后每次打开都需要输入密码才能读取日记。


## 提醒

`导出` 功能会生成明文 `data/export_diary.txt`，导出后请按需要及时移动或删除。  
密码无法找回，请妥善保存。

本项目推荐搭配，会更好看：
https://github.com/Hammster/windows-terminal-shaders


## 使用说明：
菜单使用上下方向键选择，Enter（回车）确认。

在“1. 写入 / 编辑今日”和“3. 按日期编辑”的编辑器中，Enter 用于正文换行，原有的 `Ctrl+Enter`、`Shift+Enter` 也仍可换行。
按 `Ctrl+S` 直接保存并结束本次编辑，不再弹出保存确认。退出提示中按 `Esc` 可继续编辑，直接输入文字或换行也会恢复编辑，并保留这次输入。
可以直接粘贴多行正文，换行和空行会保留，不会因回车触发保存。

在“1. 写入 / 编辑今日”里按 `F2 编辑`，选择今天已保存的一条记录即可修改原文。`Ctrl+S` 保存修改后回到追加界面，保留原记录时间，并恢复切换前的新内容草稿和光标。选择框内按 `Esc` 返回；编辑旧记录时若有未保存修改，按 `Esc` 可选择保存、放弃或继续编辑。
追加草稿只在正式保存时加入日记；修改旧记录不会顺带保存草稿。保存失败可留在编辑器继续修改和重试，正文未变化或空追加不会触发保存及云备份。

在“2.查看全部”界面里按ctrl＋f进行全局搜索。

导入需要自行在/data  文件夹下自行创建import_diary.txt，将文本粘贴进去。


 导入/导出格式                                                                                      
                                                                                                    
 ```text                                                                                            
   ————————————————————————                                                                         
   2026/6/22                                                                                        
                                                                                                    
   16:56;                                                                                           
   早上写的日记内容                                                                                 
                                                                                                    
   19:45;                                                                                           
   晚上补充的内容                                                                                   
                                                                                                    
   ————————————————————————                                                                         
   2026/6/23                                                                                        
                                                                                                    
   09:30;                                                                                           
   新一天的日记                                                                                     
 ```                                                                                                
                                                                                                    
 格式规则

| 元素    | 规则                                        | 示例                         |
| ----- | ----------------------------------------- | -------------------------- |
| 分隔线   | `——`（EM DASH）或 `————————————————————————` | 任一种都认                      |
| 日期行   | `YYYY/M/D` 或 `YYYY/MM/DD`                 | `2026/6/22` 或 `2026/06/22` |
| 日期后空行 | 一个空行，可选                                   | 解析器自动跳过                    |
| 时间行   | `HH:MM;` 或 `HH：MM；`（支持全角）                 | `16:56;`、`19：45；`          |
| 内容行   | 时间行之后的所有文字，直到底部                           | 多行、空行都保留                   |
| 结束    | 下一个时间行 或 下一组分隔线                           |                            |
           
                                                                                                    
 关键规则                                                                                           
                                                                                                    
 - 分隔线 + 日期行 + 时间行 + 内容 为一组，一组就是一天的日记                                       
 - 一天内可以有多个时间行，对应 JSON 里的 segments 数组                                             
 - 时间必须带分号结尾（; 或 ；），这是解析器区分"时间行"和"内容行"的唯一标志                        
 - 日期用 / 分隔，年/月/日，月份和日期可以是一位数（6）或两位数（06） 

## 致谢

[![LinuxDo](https://img.shields.io/badge/Community-LinuxDo-blue?style=for-the-badge)](https://linux.do/)

## 许可证

本项目基于 GNU Affero General Public License v3.0 发布，详见 [LICENSE](LICENSE)。
