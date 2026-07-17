def run_knn_person_classification(train_size, random_state):
    import pandas as pd

    from sklearn.model_selection import train_test_split, GridSearchCV
    from sklearn.preprocessing import StandardScaler, OneHotEncoder
    from sklearn.compose import ColumnTransformer
    from sklearn.pipeline import Pipeline
    from sklearn.neighbors import KNeighborsClassifier
    from sklearn.metrics import accuracy_score, precision_score, recall_score, f1_score

    # ==================== 1. 数据加载 ====================
    df = pd.read_csv("500_Person_Gender_Height_Weight_Index.csv")

    # ==================== 2. 增加 BMI 特征 ====================
    df["BMI"] = df["Weight"] / (df["Height"] / 100) ** 2

    # ==================== 3. 生成自变量和因变量 ====================
    X = df[["Height", "Weight", "Gender", "BMI"]]
    y = df["Index"]

    # ==================== 4. 数据集划分 ====================
    X_train, X_test, y_train, y_test = train_test_split(
        X,
        y,
        train_size=train_size,
        random_state=random_state,
        stratify=y
    )

    # ==================== 5. 特征预处理 ====================
    # Height、Weight、BMI 做标准化
    # Gender 做 One-Hot 编码
    preprocessor = ColumnTransformer(
        transformers=[
            ("num", StandardScaler(), ["Height", "Weight", "BMI"]),
            ("cat", OneHotEncoder(drop="if_binary"), ["Gender"])
        ]
    )

    # ==================== 6. 构建 KNN Pipeline ====================
    pipe = Pipeline(
        steps=[
            ("preprocess", preprocessor),
            ("model", KNeighborsClassifier())
        ]
    )

    # ==================== 7. 网格搜索最优参数 ====================
    param_grid = {
        "model__n_neighbors": [3, 5, 7, 9, 11, 13, 15],
        "model__weights": ["uniform", "distance"],
        "model__p": [1, 2],
        "model__metric": ["minkowski"]
    }

    grid = GridSearchCV(
        pipe,
        param_grid=param_grid,
        cv=5,
        scoring="f1_weighted",
        n_jobs=-1
    )

    grid.fit(X_train, y_train)

    # ==================== 8. 模型预测与评估 ====================
    best_model = grid.best_estimator_
    y_pred = best_model.predict(X_test)

    accuracy = accuracy_score(y_test, y_pred)
    precision = precision_score(y_test, y_pred, average="weighted", zero_division=0)
    recall = recall_score(y_test, y_pred, average="weighted", zero_division=0)
    f1 = f1_score(y_test, y_pred, average="weighted", zero_division=0)

    return float(accuracy), float(precision), float(recall), float(f1)