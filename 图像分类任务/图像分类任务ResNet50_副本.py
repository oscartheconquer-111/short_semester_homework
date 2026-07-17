# ====================Begin===================
# 导入 warnings 模块，用于屏蔽部分版本兼容提示，使运行输出更简洁。
import warnings

# 屏蔽 torchvision 中 pretrained / weights 相关的警告信息。
warnings.filterwarnings("ignore", message=".*pretrained.*", category=UserWarning)
warnings.filterwarnings("ignore", message=".*weights.*", category=UserWarning)

# 导入 PyTorch 相关模块。
import torch
import torch.nn as nn
import torch.optim as optim
from torch.utils.data import DataLoader

# datasets 用于加载 CIFAR-10 数据集，models 用于加载 ResNet50，transforms 用于图像预处理。
from torchvision import datasets, models, transforms


# ==================== 1. 参数设置 ====================
# 数据集保存路径，程序第一次运行时会自动下载 CIFAR-10 到该目录。
DATA_DIR = "./data"

# 每次送入模型训练的图片数量。
BATCH_SIZE = 64

# 训练轮数，即完整遍历训练集的次数。
NUM_EPOCHS = 5

# 学习率，控制模型参数每次更新的步长。
LEARNING_RATE = 0.001

# CIFAR-10 一共有 10 个类别。
NUM_CLASSES = 10

# 如果电脑支持 CUDA，则使用 GPU 训练；否则使用 CPU。
device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
print(f"Using device: {device}")


# ==================== 2. CIFAR-10 数据集加载 ====================
# ResNet50 在 ImageNet 上预训练，输入通常为 224x224，并使用 ImageNet 的均值和标准差归一化。
# 训练集预处理：调整尺寸、随机水平翻转、转换为张量、标准化。
train_transform = transforms.Compose([
    # 将 CIFAR-10 原始的 32x32 图片放大到 ResNet50 所需的 224x224。
    transforms.Resize((224, 224)),

    # 随机水平翻转图片，增加训练样本的多样性，提升模型泛化能力。
    transforms.RandomHorizontalFlip(),

    # 将 PIL 图片转换为 PyTorch 张量，并把像素值缩放到 0 到 1。
    transforms.ToTensor(),

    # 使用 ImageNet 的均值和标准差进行标准化，匹配预训练模型的输入分布。
    transforms.Normalize(mean=[0.485, 0.456, 0.406],
                         std=[0.229, 0.224, 0.225]),
])

# 测试集预处理：测试阶段不做随机增强，只做确定性的尺寸调整和标准化。
test_transform = transforms.Compose([
    transforms.Resize((224, 224)),
    transforms.ToTensor(),
    transforms.Normalize(mean=[0.485, 0.456, 0.406],
                         std=[0.229, 0.224, 0.225]),
])

# 加载 CIFAR-10 训练集；download=True 表示本地没有数据时自动下载。
train_dataset = datasets.CIFAR10(
    root=DATA_DIR,
    train=True,
    transform=train_transform,
    download=True,
)

# 加载 CIFAR-10 测试集，用于评价模型分类效果。
test_dataset = datasets.CIFAR10(
    root=DATA_DIR,
    train=False,
    transform=test_transform,
    download=True,
)

# 将训练集封装成 DataLoader，便于按批次读取数据。
train_loader = DataLoader(
    train_dataset,
    batch_size=BATCH_SIZE,
    shuffle=True,      # 训练时打乱数据顺序，减少样本顺序对模型的影响。
    num_workers=2,     # 使用 2 个子进程加载数据，提高读取效率。
)

# 测试集不需要打乱，方便结果复现和分析。
test_loader = DataLoader(
    test_dataset,
    batch_size=BATCH_SIZE,
    shuffle=False,
    num_workers=2,
)

# 保存 CIFAR-10 的类别名称，便于后续查看混淆矩阵对应的类别。
class_names = train_dataset.classes


# ==================== 3. ResNet50 基准模型 ====================
# 加载 ImageNet 预训练的 ResNet50。
# try 部分适配较新的 torchvision 版本，except 部分兼容旧版本写法。
try:
    weights = models.ResNet50_Weights.IMAGENET1K_V2
    model = models.resnet50(weights=weights)
except AttributeError:
    model = models.resnet50(pretrained=True)

# 原始 ResNet50 最后一层输出 1000 个 ImageNet 类别。
# 这里将全连接层替换为输出 10 个类别，以适配 CIFAR-10 分类任务。
model.fc = nn.Linear(model.fc.in_features, NUM_CLASSES)

# 将模型移动到 GPU 或 CPU。
model = model.to(device)

# 交叉熵损失函数常用于多分类任务。
criterion = nn.CrossEntropyLoss()

# Adam 优化器用于根据损失函数的梯度更新模型参数。
optimizer = optim.Adam(model.parameters(), lr=LEARNING_RATE)


# ==================== 4. 评价指标函数 ====================
def update_confusion_matrix(confusion_matrix, labels, predictions):
    """根据真实标签和预测标签更新混淆矩阵。"""
    for true_label, pred_label in zip(labels.view(-1), predictions.view(-1)):
        # 行表示真实类别，列表示预测类别。
        confusion_matrix[true_label.long(), pred_label.long()] += 1
    return confusion_matrix


def calculate_macro_f1(confusion_matrix):
    """根据混淆矩阵计算宏平均 F1-score。"""
    f1_scores = []

    for class_index in range(confusion_matrix.size(0)):
        # TP：该类别被正确预测的数量。
        tp = confusion_matrix[class_index, class_index].float()

        # FP：其他类别被错误预测为该类别的数量。
        fp = confusion_matrix[:, class_index].sum().float() - tp

        # FN：该类别被错误预测为其他类别的数量。
        fn = confusion_matrix[class_index, :].sum().float() - tp

        # 计算精确率、召回率和 F1 值；1e-8 用于避免除以 0。
        precision = tp / (tp + fp + 1e-8)
        recall = tp / (tp + fn + 1e-8)
        f1 = 2 * precision * recall / (precision + recall + 1e-8)
        f1_scores.append(f1)

    # 宏平均 F1：先分别计算每个类别的 F1，再取平均值。
    return torch.stack(f1_scores).mean().item()


def evaluate(model, data_loader):
    """在指定数据集上评价模型，返回 Accuracy、Top-5 Accuracy、F1-score 和混淆矩阵。"""
    # 设置为评估模式，关闭 Dropout、BatchNorm 的训练行为。
    model.eval()

    total = 0
    correct_top1 = 0
    correct_top5 = 0
    confusion_matrix = torch.zeros(NUM_CLASSES, NUM_CLASSES, dtype=torch.int64)

    # 评估阶段不需要计算梯度，可以节省显存并加快速度。
    with torch.no_grad():
        for images, labels in data_loader:
            images = images.to(device)
            labels = labels.to(device)

            # 前向传播，得到每张图片属于各类别的预测分数。
            outputs = model(images)

            # Top-1 预测：分数最高的类别。
            _, top1_predictions = torch.max(outputs, dim=1)

            # Top-5 预测：分数最高的前 5 个类别。
            _, top5_predictions = torch.topk(outputs, k=5, dim=1)

            total += labels.size(0)

            # 统计 Top-1 预测正确的样本数。
            correct_top1 += (top1_predictions == labels).sum().item()

            # 统计真实标签是否出现在 Top-5 预测结果中。
            correct_top5 += top5_predictions.eq(labels.view(-1, 1)).sum().item()

            # 根据 Top-1 预测结果更新混淆矩阵。
            confusion_matrix = update_confusion_matrix(
                confusion_matrix,
                labels.cpu(),
                top1_predictions.cpu(),
            )

    # 计算各项评价指标。
    accuracy = correct_top1 / total
    top5_accuracy = correct_top5 / total
    f1_score = calculate_macro_f1(confusion_matrix)

    return accuracy, top5_accuracy, f1_score, confusion_matrix


# ==================== 5. 模型训练 ====================
for epoch in range(NUM_EPOCHS):
    # 设置为训练模式，启用 BatchNorm、Dropout 等训练行为。
    model.train()

    # 记录当前 epoch 的累计损失。
    running_loss = 0.0

    for images, labels in train_loader:
        images = images.to(device)
        labels = labels.to(device)

        # 清空上一轮反向传播留下的梯度。
        optimizer.zero_grad()

        # 前向传播，计算模型输出。
        outputs = model(images)

        # 根据预测结果和真实标签计算损失。
        loss = criterion(outputs, labels)

        # 反向传播，计算每个参数的梯度。
        loss.backward()

        # 使用优化器更新模型参数。
        optimizer.step()

        # 累加当前批次的总损失。
        running_loss += loss.item() * images.size(0)

    # 计算当前 epoch 的平均损失。
    epoch_loss = running_loss / len(train_dataset)

    # 每轮训练后，在测试集上评价模型。
    accuracy, top5_accuracy, f1_score, _ = evaluate(model, test_loader)

    print(
        f"Epoch [{epoch + 1}/{NUM_EPOCHS}] "
        f"Loss: {epoch_loss:.4f} "
        f"Accuracy: {accuracy:.4f} "
        f"Top-5 Accuracy: {top5_accuracy:.4f} "
        f"F1-score: {f1_score:.4f}"
    )


# ==================== 6. 最终测试结果 ====================
# 训练结束后，再次在测试集上计算最终指标和混淆矩阵。
accuracy, top5_accuracy, f1_score, confusion_matrix = evaluate(model, test_loader)

print("\nFinal Evaluation")
print(f"Accuracy: {accuracy:.4f}")
print(f"Top-5 Accuracy: {top5_accuracy:.4f}")
print(f"F1-score: {f1_score:.4f}")

print("\nClass Names:")
print(class_names)

print("\nConfusion Matrix:")
print(confusion_matrix)
# ====================End===================
