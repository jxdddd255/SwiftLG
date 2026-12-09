# 课程会议风格报告

`paper.pdf` 使用 ACM `acmart` 双栏模板，正文中文，四页。作者顺序为王梓淇、刘绵哲。本文件不是正式 ACM 出版物。

可编辑源文件为 `paper.tex`，图表源数据为 `../figures/summary_data.json`。网络图使用 TikZ，四指标汇总图为 `aggregate_metrics.pdf`。

在安装了 TeX Live、`acmart`、`ctex` 及 Windows 中文字体的环境下运行两次：

```bash
xelatex -interaction=nonstopmode -halt-on-error paper.tex
xelatex -interaction=nonstopmode -halt-on-error paper.tex
```

其他系统可把 `fontset=windows` 换为本机可用的中文字体设置。训练中扩展V8实验尚未纳入本文，所有结果对应发布的101400步模型。

如需从数据重新绘图，安装 Matplotlib 后在项目根目录运行 `python report/plot_metrics.py`，再编译文章。
