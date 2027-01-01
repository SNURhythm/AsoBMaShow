from contextlib import chdir
from tempfile import TemporaryDirectory
from review_probe import ROOT


with TemporaryDirectory(prefix="asobma-review-") as work, chdir(work):
    from pathlib import Path
    import subprocess as sp
    root=str(ROOT)
    def source(file):
     return sp.check_output(['git','-C',root,'show',rev+':src/'+file],text=True).replace('#pragma once','')
    for rev in ['cec7b762','62287429']:
     code=source('PlatformOpen.h')+source('library/DocumentLinks.h').replace('#include "../PlatformOpen.h"','')
     code+=source('library/ReadmeTranslation.h')+source('library/ReadmeTranslation.cpp').replace('#include "ReadmeTranslation.h"','').replace('#include "DocumentLinks.h"','')
     code+=r'''
    #include <iostream>
    int main(){
     for(std::string s:{"제작자:https://example.invalid/song", "作者:www.example.invalid", "제작자: https://example.invalid/song", "custom:https://example.invalid/song","mailto:www.example.invalid"}){
       auto links = document_links::find(s);
       bool literal=false;
       for(auto &p:readme_translation::standardParts(s))if(!p.translate&&p.text.find("example.invalid")!=std::string::npos)literal=true;
       std::cout<<s<<" links="<<links.size()<<" protected="<<literal<<"\n";
     }
    }
    '''
     sp.run(['clang++','-std=c++20','-I'+root+'/src','-x','c++','-','-o','links-probe'],input=code,text=True,check=True)
     print(rev,sp.check_output(['./links-probe'],text=True).strip())
    Path('links-probe').unlink()
