"""使用已冻结的结果绘制论文四项均值，不重新运行算法。"""
import json
from pathlib import Path

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parent.parent
DESTINATION = ROOT/'report'


def main():
    DESTINATION.mkdir(exist_ok=True)
    source = json.loads((ROOT/'figures/summary_data.json').read_text())
    titles = ['Runtime (s; log scale)','HPWL (million microns)',
              'Mean displacement (row heights)','Maximum displacement (row heights)']
    colors = ['#b9c2ca','#839dba','#247a8c','#e0a23a']
    plt.rcParams.update({'font.size':9,'axes.spines.top':False,'axes.spines.right':False,
                         'pdf.fonttype':42,'font.family':'DejaVu Sans'})
    figure,axes = plt.subplots(2,2,figsize=(7.1,3.35))
    for index,item in enumerate(source):
        axis = axes.flat[index]
        methods = ['T8','Ripple','Ours_CPU']
        if index==0:
            methods.append('Ours_GPU')
        values = []
        labels = []
        for method in methods:
            value = item[method]
            if index==1:
                value /= 1000000
            values.append(value)
            labels.append(method.replace('_',' '))
        bars = axis.bar(labels,values,color=colors[:len(values)],width=.62)
        axis.set_title(titles[index],fontsize=9,loc='left')
        axis.tick_params(axis='x',labelsize=8)
        if index==0:
            axis.set_yscale('log')
            axis.set_ylim(1,450)
        else:
            axis.set_ylim(0,max(values)*1.24)
        for bar,value in zip(bars,values):
            axis.annotate(format(value,'.3f' if index==1 else '.2f'),(bar.get_x()+bar.get_width()/2,value),
                          xytext=(0,3),textcoords='offset points',ha='center',fontsize=8)
        axis.grid(axis='y',alpha=.2)
        axis.set_axisbelow(True)
    figure.tight_layout(pad=1.1,h_pad=1.5,w_pad=2)
    figure.savefig(DESTINATION/'aggregate_metrics.pdf',bbox_inches='tight')
    figure.savefig(DESTINATION/'aggregate_metrics.png',dpi=220,bbox_inches='tight')
    plt.close(figure)


if __name__=='__main__':
    main()
