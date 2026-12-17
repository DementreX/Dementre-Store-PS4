#!/usr/bin/env python3
"""Local desktop preview; uses the C++ core, not a web server or PS4 runtime."""
import argparse
import pathlib
import queue
import subprocess
import threading
import tkinter as tk
from tkinter import ttk, filedialog, messagebox

class StoreUI:
    def __init__(self, window, binary, root):
        self.window, self.binary, self.root = window, str(binary), str(root)
        self.results = queue.Queue(); self.busy = False; self.controls=[]
        window.title('Dementre Store · 0.5.0 · Linux Preview'); window.geometry('1040x660')
        window.configure(bg='#101827'); style=ttk.Style(window); style.theme_use('clam')
        style.configure('TFrame',background='#101827'); style.configure('TLabel',background='#101827',foreground='#e6edf7'); style.configure('TButton',padding=8); style.configure('Treeview',rowheight=30)
        shell=ttk.Frame(window,padding=16); shell.pack(fill='both',expand=True)
        ttk.Label(shell,text='DEMENTRE STORE',font=('Sans',24,'bold')).pack(anchor='w')
        ttk.Label(shell,text='Standalone P2P · локальный прототип Linux · PS4 PKG не собран').pack(anchor='w',pady=(0,12))
        self.tabs=ttk.Notebook(shell); self.tabs.pack(fill='both',expand=True)
        self.views={}; self.query=tk.StringVar(); self.fw=tk.StringVar(value='12.02')
        self.make_tab('catalog','Каталог',('ID','Название','Версия','FW','Источник','Байт'))
        self.make_tab('discovered','Метаданные',('Название','Title ID','Версия','FW','Страница'))
        self.make_tab('queue','Загрузки',('ID','Состояние','Ошибка'))
        self.make_tab('sources','Источники',('Имя','Тип','Вкл.','Адрес','Обновлено UTC','Ошибка'))
        self.btn('catalog','Импорт JSON',self.import_catalog); self.btn('catalog','В очередь',self.enqueue)
        ttk.Label(self.views['catalog'][1],text='FW:').pack(side='left'); ttk.Entry(self.views['catalog'][1],textvariable=self.fw,width=7).pack(side='left',padx=4)
        self.btn('discovered','HTML-файл',self.discover_file)
        self.btn('queue','Запустить выбранную',lambda:self.selected_command('queue','fetch'))
        self.btn('queue','Запустить очередь',lambda:self.run(['fetch-all'],'queue'))
        self.btn('queue','Восстановить',lambda:self.run(['recover'],'queue'))
        self.btn('queue','Убрать запись',lambda:self.selected_command('queue','remove'))
        self.btn('sources','Добавить',self.add_source)
        self.btn('sources','Синхронизировать',lambda:self.run(['source-sync'],'sources'))
        self.btn('sources','Включить',lambda:self.selected_command('sources','source-enable','1'))
        self.btn('sources','Отключить',lambda:self.selected_command('sources','source-enable','0'))
        self.btn('sources','Удалить',lambda:self.selected_command('sources','source-remove'))
        footer=ttk.Frame(shell); footer.pack(fill='x',pady=(10,0))
        ttk.Label(footer,text='Поиск:').pack(side='left'); self.entry=ttk.Entry(footer,textvariable=self.query,width=26);self.entry.pack(side='left',padx=6);self.entry.bind('<Return>',lambda _:self.refresh())
        refresh=ttk.Button(footer,text='Обновить',command=self.refresh);refresh.pack(side='left');self.controls.append(refresh)
        self.status=tk.StringVar(value='Готово'); ttk.Label(footer,textvariable=self.status,wraplength=550).pack(side='right')
        self.tabs.bind('<<NotebookTabChanged>>',lambda _:self.refresh())
        window.after(100,self.poll)
        window.protocol('WM_DELETE_WINDOW',self.close)
        self.refresh()
    def make_tab(self,key,label,columns):
        pane=ttk.Frame(self.tabs,padding=10);self.tabs.add(pane,text=label)
        bar=ttk.Frame(pane);bar.pack(fill='x',pady=(0,8)); body=ttk.Frame(pane);body.pack(fill='both',expand=True)
        tree=ttk.Treeview(body,columns=tuple(range(len(columns))),show='headings',selectmode='browse')
        for i,col in enumerate(columns):tree.heading(i,text=col);tree.column(i,width=130,minwidth=60,stretch=True)
        scroll=ttk.Scrollbar(body,orient='vertical',command=tree.yview);tree.configure(yscrollcommand=scroll.set);scroll.pack(side='right',fill='y');tree.pack(fill='both',expand=True)
        self.views[key]=(tree,bar,pane)
    def btn(self,key,label,action):
        b=ttk.Button(self.views[key][1],text=label,command=action);b.pack(side='left',padx=(0,5));self.controls.append(b)
    def current(self):
        selected=self.tabs.select();return next((k for k,v in self.views.items() if str(v[2])==selected),'catalog')
    def refresh(self,key=None):
        if self.busy:return
        key=key or self.current();cmd={'catalog':'list','discovered':'discovered','queue':'queue','sources':'sources'}[key]
        args=[cmd]+([self.query.get()] if key in ('catalog','discovered') and self.query.get() else [])
        self.run(args,key,True)
    def run(self,args,key,listing=False):
        if self.busy:return
        self.busy=True;self.status.set('Выполняется: '+args[0]);
        for b in self.controls:b.configure(state='disabled')
        def work():
            try:
                r=subprocess.run([self.binary,self.root,*args],capture_output=True,text=True,errors='replace');self.results.put((key,listing,r.returncode,r.stdout,r.stderr))
            except OSError as e:self.results.put((key,listing,1,'',str(e)))
        threading.Thread(target=work,daemon=True).start()
    def poll(self):
        try:key,listing,code,out,err=self.results.get_nowait()
        except queue.Empty:self.window.after(100,self.poll);return
        self.busy=False
        for b in self.controls:b.configure(state='normal')
        self.status.set('Ошибка выполнения' if code else 'Готово')
        if listing and not code:
            tree=self.views[key][0];tree.delete(*tree.get_children())
            for line in out.splitlines():tree.insert('','end',values=line.split('\t'))
        elif not listing:
            if code:messagebox.showerror('Dementre Store',(err or out or 'Ошибка')[-3000:])
            self.refresh(self.current())
        elif code:messagebox.showerror('Dementre Store',err[-3000:])
        if listing and self.current()!=key:self.refresh()
        self.window.after(100,self.poll)
    def selected(self,key):
        tree=self.views[key][0];sel=tree.selection()
        if not sel:messagebox.showinfo('Dementre Store','Выберите запись.');return None
        return str(tree.item(sel[0],'values')[0])
    def selected_command(self,key,cmd,*extra):
        ident=self.selected(key)
        if ident is not None:self.run([cmd,ident,*extra],key)
    def enqueue(self):
        ident=self.selected('catalog')
        if ident is not None:self.run(['enqueue',ident,self.fw.get()],'queue')
    def import_catalog(self):
        f=filedialog.askopenfilename(filetypes=[('JSON','*.json')]);
        if f and messagebox.askyesno('Доверенный манифест','Импортировать только каталог доверенного издателя. Подтверждаете источник?'):self.run(['import',f],'catalog')
    def discover_file(self):
        f=filedialog.askopenfilename(filetypes=[('HTML','*.html *.htm')]);
        if f:self.run(['discover-file',f],'discovered')
    def add_source(self):
        from tkinter import simpledialog
        name=simpledialog.askstring('Источник','Имя (латиница):');
        if not name:return
        loc=simpledialog.askstring('Источник','HTTPS-адрес авторизованной страницы или абсолютный путь HTML:');
        if loc:self.run(['source-add',name,'https' if loc.startswith('https://') else 'file',loc],'sources')
    def close(self):
        if self.busy:messagebox.showinfo('Dementre Store','Дождитесь окончания операции или завершите процесс вручную.');return
        self.window.destroy()

def main():
    p=argparse.ArgumentParser();p.add_argument('--binary',type=pathlib.Path,default=pathlib.Path('build/dementre'));p.add_argument('--root',type=pathlib.Path,default=pathlib.Path('store'));p.add_argument('--smoke',action='store_true');a=p.parse_args()
    w=tk.Tk();ui=StoreUI(w,a.binary.resolve(),a.root.resolve())
    if a.smoke:
        def check():
            if ui.busy:w.after(100,check)
            else:w.destroy()
        w.after(200,check)
    w.mainloop()
if __name__=='__main__':main()
