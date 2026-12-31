# To-do list

Keeps a list in `todo.json`, in the one folder that it is granted.

```
mkdir -p lists
factory run samples/todo/main.fact --allow-read=lists --allow-write=lists -- add water the plants
factory run samples/todo/main.fact --allow-read=lists --allow-write=lists -- done 1
```
