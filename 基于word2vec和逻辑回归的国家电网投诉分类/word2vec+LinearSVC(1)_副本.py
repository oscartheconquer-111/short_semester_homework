from gensim.models import Word2Vec
import numpy as np
import jieba#jieba分词
from sklearn.svm import LinearSVC#修改：原来使用LogisticRegression逻辑回归，现在改为LinearSVC线性支持向量机
from sklearn.metrics import classification_report#分类报告函数
class LinearSvcW2vModel(object):
    def __init__(self,w2v,labels):
        """
        初始化模型
        :param w2v: 词向量模型路径
        :param labels: 标签文件路径
        """
        #加载词向量文件
        self.w2v=self._load_w2v(w2v)
        #加载标签
        self.class_list = [x.strip() for x in open(labels, encoding='utf-8').readlines()]
        #初始化分类器
        #修改前：LogisticRegression(multi_class='multinomial', solver='lbfgs')
        #修改后：LinearSVC()
        #说明：LinearSVC适合文本分类任务，训练速度较快，适合与word2vec文本向量结合进行多分类。
        self.model=LinearSVC()
    #加载词向量模型
    def _load_w2v(self,path):
        w2v = Word2Vec.load(path)
        return w2v
    def _get_text_label(self,file):
        """
        获取文本词列表和标签
        :param file: 训练文本文件路径
        :return: 文本的词列表，文本标签
        """
        articles=[]
        labels=[]
        # 打开文本 遍历每一行
        for line in open(file, 'r', encoding='utf-8'):
            text,label=line.strip().split('\t') #提取文本内容和标签
            articles.append(jieba.lcut(text)) #文本分词
            labels.append(label)
        lens=np.array([len(x) for x in articles])
        print("Longest:{},Shortest:{},Average:{}".format(lens.max(),lens.min(),lens.mean()))
        return articles,np.array(labels).astype(np.int)
    def _compute_doc_vec_single(self,article):
        """
        返回文本中所有词的词向量的平均值作为文本向量表示
        :param article: 一个文本
        :return: 返回文本的向量表示
        """
        vec = np.zeros((self.w2v.layer1_size,), dtype=np.float32)
        n = 0
        for word in article:#遍历文本的每个词
            if word in self.w2v:#如果在词表中
                vec += self.w2v[word]#累加词向量
                n += 1 # 累加词的个数
        if n == 0:
            return vec #如果文本中的词都不在词表中，则返回全0向量，避免除以0
        return vec / n # 求均值，得到该文本的word2vec向量表示
    #计算文本的词向量表示
    def _compute_doc_vec(self,articles):
        #遍历每个文本，计算文本向量表示
        return np.row_stack([self._compute_doc_vec_single(x) for x in articles])
    def train(self,data):
        #1.读取训练数据，并对每条文本进行jieba分词，同时读取对应类别标签
        articles,labels=self._get_text_label(data)
        #2.把每条文本中的词向量取平均，得到文本级别的向量表示
        x=self._compute_doc_vec(articles)
        #3.使用LinearSVC分类器学习“文本向量”和“类别标签”之间的关系
        self.model.fit(x,labels)
    def evaluate(self,data):
        #1.读取测试数据，并进行同样的分词和标签处理
        articles, labels = self._get_text_label(data)
        #2.把测试文本转换成word2vec平均向量，保证训练和测试的特征形式一致
        x = self._compute_doc_vec(articles)
        #3.使用训练好的LinearSVC分类器预测测试文本类别
        y_pred=self.model.predict(x)
        #4.输出分类报告，包括precision、recall、f1-score和support
        return classification_report(y_pred=y_pred,
                                y_true=labels ,
                                labels=[0,1,2,3,4,5,6,7],
                                target_names=self.class_list)
if __name__ == '__main__':
    train_data='95598_1/train.txt'
    dev_data = '95598_1/test.txt'
    w2v='vectors/word2vec_new.model'
    labels='95598_1/class.txt'
    #修改：模型类由LrW2vModel改为LinearSvcW2vModel，表示当前实验为word2vec+LinearSVC
    model=LinearSvcW2vModel(w2v,labels)
    model.train(train_data)
    print(model.evaluate(dev_data))
