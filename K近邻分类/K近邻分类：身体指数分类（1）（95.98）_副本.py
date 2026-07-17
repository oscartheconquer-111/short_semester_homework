#  请在此处编写代码，实现使用 KNN 算法分类
# ====================Begin===================
# 导入必要的库



def run_knn_person_classification(
    train_size,
    random_state,
    k=5,
    metric="minkowski",
    weights="uniform",
    p=2,
    algorithm="auto"
):
    # ==================== 1. 数据加载 ====================
    import pandas as pd

    df = pd.read_csv("500_Person_Gender_Height_Weight_Index.csv")

    # ==================== 2. 将 Gender 编码为数值 ====================
    from sklearn.preprocessing import LabelEncoder

    encoder = LabelEncoder()
    df["Gender"] = encoder.fit_transform(df["Gender"])

    # ==================== 3. 生成自变量和因变量 ====================
    X = df[["Height", "Weight", "Gender"]]
    y = df["Index"]

    # ==================== 4. 数据集划分 ====================
    from sklearn.model_selection import train_test_split

    X_train, X_test, y_train, y_test = train_test_split(
        X,
        y,
        train_size=train_size,
        random_state=random_state,
        stratify=y
    )

    # ==================== 5. 特征标准化 ====================
    from sklearn.preprocessing import StandardScaler

    scaler = StandardScaler()
    X_train_scaled = scaler.fit_transform(X_train)
    X_test_scaled = scaler.transform(X_test)

    # ==================== 6. KNN 模型训练 ====================
    from sklearn.neighbors import KNeighborsClassifier

    model = KNeighborsClassifier(
        n_neighbors=k,
        metric=metric,
        weights=weights,
        p=p,
        algorithm=algorithm
    )

    model.fit(X_train_scaled, y_train)

    # ==================== 7. 模型预测与评估 ====================
    from sklearn.metrics import accuracy_score, precision_score, recall_score, f1_score

    y_pred = model.predict(X_test_scaled)

    accuracy = accuracy_score(y_test, y_pred)
    precision = precision_score(y_test, y_pred, average="weighted", zero_division=0)
    recall = recall_score(y_test, y_pred, average="weighted", zero_division=0)
    f1 = f1_score(y_test, y_pred, average="weighted", zero_division=0)

    return float(accuracy), float(precision), float(recall), float(f1)